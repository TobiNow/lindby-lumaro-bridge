#include "radio.h"

#include <Arduino.h>
#include <string.h>

// On-air packet of the nRF52 RADIO: [preamble 8 bit] [address] [payload, fixed length].
//
// TX: the address (4 bytes) is the first preamble symbol of our frame (32 chips), the payload
//     the rest (168 bytes with the remote's 8-symbol preamble). So on air there is only the 8-bit
//     hardware preamble in front of the remote's own frame. Each slot of a round can point to a
//     different chip buffer (byte 11 depends on the band); PACKETPTR and the address registers
//     are set per frame.
// RX: the address (5 bytes) is the SFD (symbol 7 + first 8 chips of symbol A); the payload is
//     the 131 bytes after it (rest of A, PHR, MAC).
//
// The address is sent as one number, least significant bit first: BASE0 holds the low bytes
// (the upper ones of BASE0 if BALEN < 4), PREFIX0 the top byte. Hence the bit reversal below.
// The payload is sent MSB first (ENDIAN = Big), like our chip bytes.

namespace radio {

static const int TX_ADDR_BYTES = 4;
static const int MAX_SLOTS = 16;

static uint8_t rxBuf[lumaro::RX_BYTES];      // the radio writes here by DMA
static bool rxOn = false;
static uint16_t rxMhz = 0;

bool validPower(int dbm) {
  static const int ok[] = {8, 7, 6, 5, 4, 3, 2, 0, -4, -8, -12, -16, -20, -40};
  for (int v : ok) if (v == dbm) return true;
  return false;
}

void setPower(int8_t dbm) { NRF_RADIO->TXPOWER = (uint8_t)dbm; }

static void disable() {
  NRF_RADIO->SHORTS = 0;
  NRF_RADIO->EVENTS_DISABLED = 0;
  NRF_RADIO->TASKS_DISABLE = 1;
  while (!NRF_RADIO->EVENTS_DISABLED) {}
  NRF_RADIO->EVENTS_DISABLED = 0;
}

// first chip (MSB of bytes[0]) -> bit 0 of the address number
static void addressRegs(const uint8_t *bytes, int n, uint32_t &base, uint32_t &prefix) {
  uint64_t v = 0;
  for (int i = 0; i < 8 * n; i++)
    if ((bytes[i / 8] >> (7 - i % 8)) & 1) v |= (uint64_t)1 << i;
  int balen = n - 1;
  base = (uint32_t)(v << (8 * (4 - balen)));
  prefix = (uint32_t)(v >> (8 * balen)) & 0xFF;
}

static void setAddress(const uint8_t *bytes, int n) {
  uint32_t base, prefix;
  addressRegs(bytes, n, base, prefix);
  NRF_RADIO->BASE0 = base;
  NRF_RADIO->PREFIX0 = prefix;
}

// CPU cycle counter (DWT), 64 cycles per microsecond
static void cycInit() {
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}
static inline uint32_t cyc() { return DWT->CYCCNT; }

static void setPacket(int addrBytes, int payload) {
  NRF_RADIO->PCNF0 = 0;                                     // no S0 / LENGTH / S1, 8-bit preamble
  NRF_RADIO->PCNF1 = (payload << RADIO_PCNF1_MAXLEN_Pos) |
                     (payload << RADIO_PCNF1_STATLEN_Pos) |
                     ((addrBytes - 1) << RADIO_PCNF1_BALEN_Pos) |
                     (RADIO_PCNF1_ENDIAN_Big << RADIO_PCNF1_ENDIAN_Pos) |
                     (RADIO_PCNF1_WHITEEN_Disabled << RADIO_PCNF1_WHITEEN_Pos);
}

void init(int8_t dbm) {
  // the radio needs the crystal oscillator (frequency accuracy)
  NRF_CLOCK->EVENTS_HFCLKSTARTED = 0;
  NRF_CLOCK->TASKS_HFCLKSTART = 1;
  while (!NRF_CLOCK->EVENTS_HFCLKSTARTED) {}

  NRF_RADIO->POWER = 1;
  disable();
  NRF_RADIO->MODE = RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos;
  NRF_RADIO->MODECNF0 = (RADIO_MODECNF0_RU_Fast << RADIO_MODECNF0_RU_Pos) |
                        (RADIO_MODECNF0_DTX_Center << RADIO_MODECNF0_DTX_Pos);
  NRF_RADIO->CRCCNF = 0;                                    // no CRC (the frame has its own)
  NRF_RADIO->TXADDRESS = 0;
  NRF_RADIO->RXADDRESSES = 1;
  setPower(dbm);
}

static inline void minMax(uint32_t v, uint32_t &mn, uint32_t &mx, uint32_t &sum) {
  if (v < mn) mn = v;
  if (v > mx) mx = v;
  sum += v;
}

BurstStats burst(const Slot *slots, int n, int chipBytes, uint32_t durationUs) {
  BurstStats s = {};
  s.rampMin = s.frameMin = s.slotMin = UINT32_MAX;
  if (n <= 0 || chipBytes <= TX_ADDR_BYTES || chipBytes - TX_ADDR_BYTES > 255) return s;
  if (n > MAX_SLOTS) n = MAX_SLOTS;
  uint32_t base[MAX_SLOTS], prefix[MAX_SLOTS];
  for (int i = 0; i < n; i++) addressRegs(slots[i].chips, TX_ADDR_BYTES, base[i], prefix[i]);
  rxStop();
  disable();
  cycInit();
  setPacket(TX_ADDR_BYTES, chipBytes - TX_ADDR_BYTES);
  NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk;
  uint32_t start = micros();
  uint32_t lastStart = 0;
  bool first = true;
  do {
    for (int i = 0; i < n; i++) {
      // radio is DISABLED here: frequency, address and buffer may be changed
      NRF_RADIO->FREQUENCY = slots[i].mhz - 2400;
      NRF_RADIO->BASE0 = base[i];
      NRF_RADIO->PREFIX0 = prefix[i];
      NRF_RADIO->PACKETPTR = (uint32_t)(slots[i].chips + TX_ADDR_BYTES);
      NRF_RADIO->EVENTS_READY = 0;
      NRF_RADIO->EVENTS_DISABLED = 0;
      uint32_t t0 = cyc();
      NRF_RADIO->TASKS_TXEN = 1;                            // READY->START, END->DISABLE
      while (!NRF_RADIO->EVENTS_READY) {}
      uint32_t t1 = cyc();
      while (!NRF_RADIO->EVENTS_DISABLED) {}
      uint32_t t2 = cyc();
      minMax((t1 - t0) / 64, s.rampMin, s.rampMax, s.rampSum);
      minMax((t2 - t0) / 64, s.frameMin, s.frameMax, s.frameSum);
      if (!first) minMax((t0 - lastStart) / 64, s.slotMin, s.slotMax, s.slotSum);
      first = false;
      lastStart = t0;
      s.frames++;
    }
    s.rounds++;
  } while (micros() - start < durationUs);
  s.us = micros() - start;
  NRF_RADIO->SHORTS = 0;
  return s;
}

void rxStart(uint16_t mhz) {
  disable();
  uint8_t sync[lumaro::RX_SYNC_BYTES];
  lumaro::rxSync(sync);
  setPacket(lumaro::RX_SYNC_BYTES, lumaro::RX_BYTES);
  setAddress(sync, lumaro::RX_SYNC_BYTES);
  NRF_RADIO->FREQUENCY = mhz - 2400;
  NRF_RADIO->PACKETPTR = (uint32_t)rxBuf;
  // keep receiving: after each packet start again at once; measure RSSI at the address match
  NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_START_Msk |
                      RADIO_SHORTS_ADDRESS_RSSISTART_Msk;
  NRF_RADIO->EVENTS_END = 0;
  NRF_RADIO->TASKS_RXEN = 1;
  rxOn = true;
  rxMhz = mhz;
}

void rxStop() {
  if (!rxOn) return;
  disable();
  rxOn = false;
}

bool rxActive() { return rxOn; }

uint16_t rxFreq() { return rxOn ? rxMhz : 0; }

bool rxPoll(uint8_t out[lumaro::RX_BYTES], int &rssiDbm) {
  if (!rxOn || !NRF_RADIO->EVENTS_END) return false;
  NRF_RADIO->EVENTS_END = 0;
  // the radio only writes the buffer again after the next 40-chip sync match (the next real
  // frame on this frequency comes ~8 ms later), so copying right away is safe in practice
  memcpy(out, rxBuf, lumaro::RX_BYTES);
  rssiDbm = -(int)NRF_RADIO->RSSISAMPLE;
  return true;
}

}  // namespace radio
