#include "lumaro_frame.h"

namespace lumaro {

static const uint32_t WORD = 0xC0EF5CD9;   // chips of symbol 0 as seen by an FSK receiver

static uint32_t rotl(uint32_t x, int n) { return n ? (x << n) | (x >> (32 - n)) : x; }

// symbol n: rotate the base word left by 4*((8 - n) % 8) chips, invert for n >= 8
uint32_t symbolChips(uint8_t n) {
  uint32_t c = rotl(WORD, 4 * ((8 - (n & 7)) % 8));
  return n >= 8 ? ~c : c;
}

// symbol-boundary rule: the last chip of a symbol is inverted when exactly one of it and the
// next symbol is in {2,3,4,5,A,B,C,D} (the FSK view of the O-QPSK phase between symbols)
static bool flipSet(uint8_t n) {
  uint8_t m = n & 7;
  return m >= 2 && m <= 5;
}

uint16_t crcKermit(const uint8_t *d, int n) {
  uint16_t crc = 0;
  for (int i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
  }
  return crc;
}

uint8_t defaultK(uint16_t mhz) {
  switch (mhz) {
    case 2404: case 2407: return K_2404;
    case 2442: case 2445: return K_2442;
    case 2472: case 2475: return K_2472;
    default: return (uint8_t)(0x52 + (mhz - 2400));
  }
}

uint8_t checksumK(const uint8_t mac[MAC_LEN]) {
  uint8_t s = 0;
  for (int i = 0; i < 11; i++) s += mac[i];
  return (uint8_t)(mac[11] - s);
}

void buildMac(const Remote &r, uint8_t seq, uint8_t group, uint8_t b9, uint8_t b10, uint8_t k,
              uint8_t mac[MAC_LEN]) {
  static const uint8_t hdr[5] = {0x00, 0x27, 0xAB, 0x0B, 0x29};
  for (int i = 0; i < 5; i++) mac[i] = hdr[i];
  mac[5] = r.id[0];
  mac[6] = r.id[1];
  mac[7] = seq;
  mac[8] = group;
  mac[9] = b9;
  mac[10] = b10;
  uint16_t s = k;
  for (int i = 0; i < 11; i++) s += mac[i];
  mac[11] = s & 0xFF;
  mac[12] = r.b12;
  uint16_t crc = crcKermit(mac, 13);
  mac[13] = crc & 0xFF;
  mac[14] = crc >> 8;
}

int buildChips(const uint8_t mac[MAC_LEN], uint8_t *out, int pre) {
  if (pre < 1) pre = 1;
  if (pre > MAX_PRE_SYMBOLS) pre = MAX_PRE_SYMBOLS;
  uint8_t sym[symbolsFor(MAX_PRE_SYMBOLS)];
  int ns = 0;
  for (int i = 0; i < pre; i++) sym[ns++] = 0;
  sym[ns++] = 0x7; sym[ns++] = 0xA;            // SFD A7, low nibble first
  sym[ns++] = 0xF; sym[ns++] = 0x0;            // PHR 0x0F = 15 bytes
  for (int i = 0; i < MAC_LEN; i++) { sym[ns++] = mac[i] & 0x0F; sym[ns++] = mac[i] >> 4; }
  sym[ns++] = 0;                               // trailing symbol: completes the last CRC symbol
  for (int i = 0; i < ns; i++) {
    uint32_t c = symbolChips(sym[i]);
    if (i + 1 < ns && flipSet(sym[i]) != flipSet(sym[i + 1])) c ^= 1;
    out[4 * i + 0] = c >> 24;
    out[4 * i + 1] = c >> 16;
    out[4 * i + 2] = c >> 8;
    out[4 * i + 3] = c;
  }
  return 4 * ns;
}

void rxSync(uint8_t out[RX_SYNC_BYTES]) {
  uint8_t mac[MAC_LEN] = {0};
  uint8_t chips[CHIP_BYTES];
  buildChips(mac, chips);                      // the sync part does not depend on the MAC
  for (int i = 0; i < RX_SYNC_BYTES; i++) out[i] = chips[RX_SYNC_OFFSET + i];
}

static int popcount32(uint32_t x) {
  int n = 0;
  while (x) { x &= x - 1; n++; }
  return n;
}

// 32 chips -> nibble, or -1 if no symbol is close enough
static int symbolOf(uint32_t c, int maxErr) {
  int best = -1, bestErr = 33;
  for (int n = 0; n < 16; n++) {
    int e = popcount32((c ^ symbolChips(n)) & 0xFFFFFFFEu);
    if (e < bestErr) { bestErr = e; best = n; }
  }
  return bestErr <= maxErr ? best : -1;
}

bool decodeRx(const uint8_t rx[RX_BYTES], uint8_t mac[MAC_LEN], int maxErr) {
  int nib[2 + 2 * MAC_LEN];
  for (int i = 0; i < 2 + 2 * MAC_LEN; i++) {
    const uint8_t *p = rx + RX_SKIP + 4 * i;
    uint32_t c = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    nib[i] = symbolOf(c, maxErr);
    if (nib[i] < 0) return false;
  }
  if (nib[0] != 0xF || nib[1] != 0x0) return false;          // PHR 0x0F
  for (int i = 0; i < MAC_LEN; i++) mac[i] = nib[2 + 2 * i] | (nib[3 + 2 * i] << 4);
  uint16_t crc = crcKermit(mac, 13);
  return mac[13] == (crc & 0xFF) && mac[14] == (crc >> 8);
}

}  // namespace lumaro
