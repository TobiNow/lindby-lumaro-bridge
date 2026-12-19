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

static uint8_t rxBuf[RX_MAX_BYTES];          // the radio writes here by DMA
static RxConfig rxc = {false, 0, {0}, lumaro::RX_BYTES, 5};
static bool rxcSet = false;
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
  NRF_RADIO->CRCCNF = 0;                                    // bleTest() turns the CRC on
}

static uint8_t bitrev8(uint8_t b) {
  b = (b & 0xF0) >> 4 | (b & 0x0F) << 4;
  b = (b & 0xCC) >> 2 | (b & 0x33) << 2;
  return (b & 0xAA) >> 1 | (b & 0x55) << 1;
}

void rxConfigure(const RxConfig &c) {
  rxc = c;
  if (rxc.len < 1 || rxc.len > RX_MAX_BYTES) rxc.len = RX_MAX_BYTES;
  if (rxc.syncLen < 2 || rxc.syncLen > 5) rxc.syncLen = 5;
  rxcSet = true;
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
  NRF_RADIO->MODE = RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos;   // sending: always BLE 1M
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
  if (!rxcSet) {
    lumaro::rxSync(rxc.sync);
    rxcSet = true;
  }
  uint8_t sync[5];
  const int sl = rxc.syncLen;
  for (int i = 0; i < sl; i++) {
    uint8_t b = rxc.sync[(rxc.order & 2) ? sl - 1 - i : i];
    sync[i] = (rxc.order & 1) ? bitrev8(b) : b;
  }
  NRF_RADIO->MODE = (rxc.nrfMode ? RADIO_MODE_MODE_Nrf_1Mbit : RADIO_MODE_MODE_Ble_1Mbit) << RADIO_MODE_MODE_Pos;
  setPacket(sl, rxc.len);
  setAddress(sync, sl);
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

bool rxPoll(uint8_t out[RX_MAX_BYTES], int &rssiDbm) {
  if (!rxOn || !NRF_RADIO->EVENTS_END) return false;
  NRF_RADIO->EVENTS_END = 0;
  // the radio only writes the buffer again after the next 40-chip sync match (the next real
  // frame on this frequency comes ~8 ms later), so copying right away is safe in practice
  memcpy(out, rxBuf, rxc.len);
  rssiDbm = -(int)NRF_RADIO->RSSISAMPLE;
  return true;
}

static int rssiNow() {
  NRF_RADIO->EVENTS_RSSIEND = 0;
  NRF_RADIO->TASKS_RSSISTART = 1;
  while (!NRF_RADIO->EVENTS_RSSIEND) {}
  return -(int)NRF_RADIO->RSSISAMPLE;
}

void rssiPass(RssiStat *st, int n, uint32_t dwellUs, int hotDbm) {
  rxStop();
  disable();
  NRF_RADIO->MODE = RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos;
  setPacket(5, RX_MAX_BYTES);
  NRF_RADIO->PACKETPTR = (uint32_t)rxBuf;
  for (int i = 0; i < n; i++) {
    disable();
    NRF_RADIO->FREQUENCY = st[i].mhz - 2400;
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk;
    NRF_RADIO->EVENTS_READY = 0;
    NRF_RADIO->TASKS_RXEN = 1;
    while (!NRF_RADIO->EVENTS_READY) {}
    delayMicroseconds(20);                                  // let the receiver settle
    uint32_t t0 = micros();
    while (micros() - t0 < dwellUs) {
      int v = rssiNow();
      if (v > st[i].maxDbm) st[i].maxDbm = v;
      st[i].sum += v;
      st[i].n++;
      if (v >= hotDbm) st[i].hot++;
    }
    yield();
  }
  disable();
}

int burstLog(uint16_t mhz, uint32_t ms, int thrDbm, Burst *out, int maxN, uint32_t &samples) {
  rxStop();
  disable();
  cycInit();
  NRF_RADIO->MODE = RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos;
  setPacket(5, RX_MAX_BYTES);
  NRF_RADIO->PACKETPTR = (uint32_t)rxBuf;
  NRF_RADIO->FREQUENCY = mhz - 2400;
  NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk;
  NRF_RADIO->EVENTS_READY = 0;
  NRF_RADIO->TASKS_RXEN = 1;
  while (!NRF_RADIO->EVENTS_READY) {}
  delayMicroseconds(20);
  int n = 0;
  bool in = false;
  uint32_t bStart = 0, lastHot = 0;
  int bMax = -200;
  samples = 0;
  uint32_t c0 = cyc(), lastYield = 0;
  const uint32_t endUs = ms * 1000;
  for (;;) {
    int v = rssiNow();
    uint32_t t = (cyc() - c0) / 64;                         // us since start (wraps after 67 s)
    samples++;
    if (v >= thrDbm) {
      if (!in) { in = true; bStart = t; bMax = v; }
      if (v > bMax) bMax = v;
      lastHot = t;
    } else if (in && t - lastHot > 30) {
      in = false;
      if (n < maxN) out[n++] = {bStart, (uint16_t)min<uint32_t>(lastHot - bStart + 1, 65535), (int8_t)bMax};
    }
    if (t >= endUs) break;
    if (!in && t - lastYield > 100000) { lastYield = t; yield(); }   // keep USB alive, only between bursts
  }
  disable();
  return n;
}

BleStats bleTest(uint8_t ch, uint32_t ms) {
  static uint8_t buf[258];
  BleStats s = {};
  s.rssiMax = -200;
  rxStop();
  disable();
  NRF_RADIO->MODE = RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos;
  NRF_RADIO->PCNF0 = (1 << RADIO_PCNF0_S0LEN_Pos) | (8 << RADIO_PCNF0_LFLEN_Pos) |
                     (RADIO_PCNF0_PLEN_8bit << RADIO_PCNF0_PLEN_Pos);
  NRF_RADIO->PCNF1 = (255 << RADIO_PCNF1_MAXLEN_Pos) | (3 << RADIO_PCNF1_BALEN_Pos) |
                     (RADIO_PCNF1_ENDIAN_Little << RADIO_PCNF1_ENDIAN_Pos) |
                     (RADIO_PCNF1_WHITEEN_Enabled << RADIO_PCNF1_WHITEEN_Pos);
  NRF_RADIO->BASE0 = 0x89BED600;
  NRF_RADIO->PREFIX0 = 0x8E;
  NRF_RADIO->CRCCNF = (RADIO_CRCCNF_LEN_Three << RADIO_CRCCNF_LEN_Pos) |
                      (RADIO_CRCCNF_SKIPADDR_Skip << RADIO_CRCCNF_SKIPADDR_Pos);
  NRF_RADIO->CRCPOLY = 0x00065B;
  NRF_RADIO->CRCINIT = 0x555555;
  NRF_RADIO->DATAWHITEIV = ch;
  NRF_RADIO->FREQUENCY = ch == 37 ? 2 : ch == 38 ? 26 : 80;
  NRF_RADIO->PACKETPTR = (uint32_t)buf;
  NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_START_Msk |
                      RADIO_SHORTS_ADDRESS_RSSISTART_Msk;
  NRF_RADIO->EVENTS_END = 0;
  NRF_RADIO->TASKS_RXEN = 1;
  uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    if (!NRF_RADIO->EVENTS_END) { yield(); continue; }
    NRF_RADIO->EVENTS_END = 0;
    if (!NRF_RADIO->CRCSTATUS) { s.crcErr++; continue; }
    s.ok++;
    int rssi = -(int)NRF_RADIO->RSSISAMPLE;
    if (rssi > s.rssiMax) s.rssiMax = rssi;
    if (buf[1] < 6) continue;                               // no advertiser address
    bool known = false;
    for (int i = 0; i < s.nAddr; i++) known |= !memcmp(s.addr[i], buf + 2, 6);
    if (!known && s.nAddr < 8) {
      memcpy(s.addr[s.nAddr], buf + 2, 6);
      s.rssi[s.nAddr] = rssi;
      s.type[s.nAddr] = buf[0] & 0x0F;
      s.nAddr++;
    }
  }
  disable();
  NRF_RADIO->CRCCNF = 0;
  return s;
}

}  // namespace radio
