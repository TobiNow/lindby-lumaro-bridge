#include "radio.h"

#include "arduino_fw.h"
#include <string.h>

#include "board.h"
#include "txlimit.h"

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
//
// Every wait for a RADIO or CLOCK event has a timeout (CPU cycle counter). On a timeout the radio
// is powered off and on again (that resets all its registers), set up again and left DISABLED;
// the caller reports it ("err radio timeout") and fault() counts it.

namespace radio {

static const int TX_ADDR_BYTES = 4;
static const int MAX_SLOTS = 16;

static uint8_t rxBuf[RX_MAX_BYTES];          // the radio writes here by DMA
static RxConfig rxc = {false, 0, {0}, lumaro::RX_BYTES, 5};
static bool rxcSet = false;
static bool rxOn = false;
static uint16_t rxMhz = 0;
static int8_t txDbm = 0;
static uint32_t faults = 0;

bool validPower(int dbm) { return txlimit::validPower(dbm); }

// the cap is enforced here too: anything above it (or not a chip step) becomes the cap
void setPower(int8_t dbm) {
  txDbm = (int8_t)txlimit::clampPower(dbm);
  NRF_RADIO->TXPOWER = (uint8_t)txDbm;
}

int8_t power() { return txDbm; }

uint32_t faultCount() { return faults; }

// CPU cycle counter (DWT), 64 cycles per microsecond
static void cycInit() {
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}
static inline uint32_t cyc() { return DWT->CYCCNT; }

// waits until the event register is set; false after `us` microseconds
static bool waitEvent(volatile uint32_t &ev, uint32_t us) {
  uint32_t t0 = cyc(), lim = us * 64;
  while (!ev)
    if (cyc() - t0 > lim) return false;
  return true;
}

// timeouts (generous: ramp-up 40-140 us, the longest frame 236 bytes = 1.9 ms, RSSI 0.25 us,
// crystal start ~0.4 ms)
static const uint32_t T_DISABLE_US = 1000, T_READY_US = 1000, T_FRAME_US = 5000, T_RSSI_US = 100,
                      T_HFCLK_US = 100000;

static void baseConfig() {
  NRF_RADIO->MODE = RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos;
  NRF_RADIO->MODECNF0 = (RADIO_MODECNF0_RU_Fast << RADIO_MODECNF0_RU_Pos) |
                        (RADIO_MODECNF0_DTX_Center << RADIO_MODECNF0_DTX_Pos);
  NRF_RADIO->CRCCNF = 0;                                    // no CRC (the frame has its own)
  NRF_RADIO->TXADDRESS = 0;
  NRF_RADIO->RXADDRESSES = 1;
  setPower(txDbm);
}

// radio stuck: power cycle it (resets every RADIO register, state DISABLED), set it up again
static void recover() {
  faults++;
  NRF_RADIO->SHORTS = 0;
  NRF_RADIO->POWER = 0;
  NRF_RADIO->POWER = 1;
  baseConfig();
  rxOn = false;
}

static bool disable() {
  NRF_RADIO->SHORTS = 0;
  NRF_RADIO->EVENTS_DISABLED = 0;
  NRF_RADIO->TASKS_DISABLE = 1;
  bool ok = waitEvent(NRF_RADIO->EVENTS_DISABLED, T_DISABLE_US);
  NRF_RADIO->EVENTS_DISABLED = 0;
  if (!ok) recover();
  return ok;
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

bool init(int8_t dbm) {
  cycInit();
  // the radio needs the crystal oscillator (frequency accuracy)
  NRF_CLOCK->EVENTS_HFCLKSTARTED = 0;
  NRF_CLOCK->TASKS_HFCLKSTART = 1;
  bool clk = waitEvent(NRF_CLOCK->EVENTS_HFCLKSTARTED, T_HFCLK_US);
  txDbm = (int8_t)txlimit::clampPower(dbm);
  NRF_RADIO->POWER = 1;
  bool ok = disable();
  baseConfig();
  return clk && ok;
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
  if (!disable()) { s.fault = true; return s; }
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
      if (!waitEvent(NRF_RADIO->EVENTS_READY, T_READY_US)) { s.fault = true; break; }
      uint32_t t1 = cyc();
      if (!waitEvent(NRF_RADIO->EVENTS_DISABLED, T_FRAME_US)) { s.fault = true; break; }
      uint32_t t2 = cyc();
      minMax((t1 - t0) / 64, s.rampMin, s.rampMax, s.rampSum);
      minMax((t2 - t0) / 64, s.frameMin, s.frameMax, s.frameSum);
      if (!first) minMax((t0 - lastStart) / 64, s.slotMin, s.slotMax, s.slotSum);
      first = false;
      lastStart = t0;
      s.frames++;
    }
    if (s.fault) break;
    s.rounds++;
    board::wdtFeed();
  } while (micros() - start < durationUs);
  s.us = micros() - start;
  NRF_RADIO->SHORTS = 0;
  if (s.fault) recover();                                  // stops any transmission, radio DISABLED
  return s;
}

void rxStart(uint16_t mhz) {
  if (!disable()) return;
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
  // after a packet the radio waits in RXIDLE (no END->START short), so the buffer cannot change
  // while rxPoll copies it; rxPoll starts the next packet. Measure RSSI at the address match.
  NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_ADDRESS_RSSISTART_Msk;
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
  // the radio is in RXIDLE now and does not write rxBuf until the next START: copy, then listen on
  // (the remote repeats every frame on a frequency every ~8 ms, the loop polls every ~1 ms)
  memcpy(out, rxBuf, rxc.len);
  rssiDbm = -(int)NRF_RADIO->RSSISAMPLE;
  NRF_RADIO->TASKS_START = 1;
  return true;
}

// -1000 if the RSSI measurement does not finish (radio recovered; callers stop)
static const int RSSI_FAULT = -1000;
static int rssiNow() {
  NRF_RADIO->EVENTS_RSSIEND = 0;
  NRF_RADIO->TASKS_RSSISTART = 1;
  if (!waitEvent(NRF_RADIO->EVENTS_RSSIEND, T_RSSI_US)) { recover(); return RSSI_FAULT; }
  return -(int)NRF_RADIO->RSSISAMPLE;
}

bool rssiPass(RssiStat *st, int n, uint32_t dwellUs, int hotDbm) {
  rxStop();
  if (!disable()) return false;
  NRF_RADIO->MODE = RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos;
  setPacket(5, RX_MAX_BYTES);
  NRF_RADIO->PACKETPTR = (uint32_t)rxBuf;
  for (int i = 0; i < n; i++) {
    board::wdtFeed();
    if (!disable()) return false;
    NRF_RADIO->FREQUENCY = st[i].mhz - 2400;
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk;
    NRF_RADIO->EVENTS_READY = 0;
    NRF_RADIO->TASKS_RXEN = 1;
    if (!waitEvent(NRF_RADIO->EVENTS_READY, T_READY_US)) { recover(); return false; }
    delayMicroseconds(20);                                  // let the receiver settle
    uint32_t t0 = micros();
    while (micros() - t0 < dwellUs) {
      int v = rssiNow();
      if (v == RSSI_FAULT) return false;
      if (v > st[i].maxDbm) st[i].maxDbm = v;
      st[i].sum += v;
      st[i].n++;
      if (v >= hotDbm) st[i].hot++;
    }
    yield();
  }
  return disable();
}

int burstLog(uint16_t mhz, uint32_t ms, int thrDbm, Burst *out, int maxN, uint32_t &samples) {
  samples = 0;
  rxStop();
  if (!disable()) return -1;
  cycInit();
  NRF_RADIO->MODE = RADIO_MODE_MODE_Ble_1Mbit << RADIO_MODE_MODE_Pos;
  setPacket(5, RX_MAX_BYTES);
  NRF_RADIO->PACKETPTR = (uint32_t)rxBuf;
  NRF_RADIO->FREQUENCY = mhz - 2400;
  NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk;
  NRF_RADIO->EVENTS_READY = 0;
  NRF_RADIO->TASKS_RXEN = 1;
  if (!waitEvent(NRF_RADIO->EVENTS_READY, T_READY_US)) { recover(); return -1; }
  delayMicroseconds(20);
  int n = 0;
  bool in = false;
  uint32_t bStart = 0, lastHot = 0;
  int bMax = -200;
  uint32_t c0 = cyc(), lastYield = 0;
  const uint32_t endUs = ms * 1000;
  for (;;) {
    int v = rssiNow();
    if (v == RSSI_FAULT) return -1;
    uint32_t t = (cyc() - c0) / 64;                         // us since start (wraps after 67 s)
    samples++;
    if (v >= thrDbm) {
      if (!in) { in = true; bStart = t; bMax = v; }
      if (v > bMax) bMax = v;
      lastHot = t;
    } else if (in && t - lastHot > 30) {
      in = false;
      if (n < maxN) out[n++] = {bStart, (uint16_t)(lastHot - bStart + 1 < 65535u ? lastHot - bStart + 1 : 65535u), (int8_t)bMax};
    }
    if (t >= endUs) break;
    if (!in && t - lastYield > 100000) { lastYield = t; board::wdtFeed(); yield(); }   // USB, only between bursts
    if (t - lastYield > 1000000) { lastYield = t; board::wdtFeed(); }    // a "burst" longer than 1 s
  }
  return disable() ? n : -1;
}

BleStats bleTest(uint8_t ch, uint32_t ms) {
  static uint8_t buf[258];
  BleStats s = {};
  s.rssiMax = -200;
  rxStop();
  if (!disable()) { s.fault = true; return s; }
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
    board::wdtFeed();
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
  if (!disable()) s.fault = true;
  NRF_RADIO->CRCCNF = 0;
  return s;
}

}  // namespace radio
