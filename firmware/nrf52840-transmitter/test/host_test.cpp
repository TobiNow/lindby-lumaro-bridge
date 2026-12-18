// PC test.
// stdout: MAC and chip bytes for a few frames; tools/check_frame.py compares them with an
//         independent Python implementation.
// stderr + exit code: receive-path self test (sync position, decoding with chip errors).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/lumaro_frame.h"
using namespace lumaro;

static int rxTests() {
  int bad = 0, total = 0;
  uint8_t sync[RX_SYNC_BYTES];
  rxSync(sync);
  srand(1);
  for (int t = 0; t < 2000; t++) {
    Remote r = {{(uint8_t)rand(), (uint8_t)rand()}, (uint8_t)rand()};
    uint8_t mac[MAC_LEN], chips[CHIP_BYTES], got[MAC_LEN];
    buildMac(r, rand(), rand() % 5, rand(), rand(), mac);
    buildChips(mac, chips);
    // the first place the sync matches, at any bit position, must be RX_SYNC_OFFSET
    // (later matches inside the data are harmless: the receiver is busy by then, and a
    // false sync after a missed real one fails the CRC)
    int hits = 0;
    for (int bit = 0; bit <= 8 * RX_SYNC_OFFSET; bit++) {
      bool m = true;
      for (int k = 0; k < 8 * RX_SYNC_BYTES && m; k++) {
        int a = bit + k;
        m = ((chips[a / 8] >> (7 - a % 8)) & 1) == ((sync[k / 8] >> (7 - k % 8)) & 1);
      }
      if (m) hits += (bit == 8 * RX_SYNC_OFFSET) ? 1 : 100;
    }
    const uint8_t *rx = chips + RX_SYNC_OFFSET + RX_SYNC_BYTES;
    uint8_t noisy[RX_BYTES];
    memcpy(noisy, rx, RX_BYTES);
    int errs = t % 4;                                   // 0-3 wrong chips per symbol
    for (int s = 0; s < 32; s++)
      for (int e = 0; e < errs; e++) {
        int bit = RX_SKIP * 8 + 32 * s + rand() % 32;
        noisy[bit / 8] ^= 0x80 >> (bit % 8);
      }
    bool ok = decodeRx(noisy, got, 4) && !memcmp(got, mac, MAC_LEN);
    // a frame with one wrong MAC byte must be rejected by the CRC
    uint8_t broken[RX_BYTES];
    memcpy(broken, rx, RX_BYTES);
    broken[RX_SKIP + 4 * 2 + 4 * (2 * (t % 13))] ^= 0xFF;   // invert one MAC symbol
    bool rejected = !decodeRx(broken, got, 4) || memcmp(got, mac, MAC_LEN);
    total++;
    if (hits != 1 || !ok || !rejected) {
      bad++;
      if (bad < 5) fprintf(stderr, "rx test %d: hits %d ok %d rejected %d\n", t, hits, ok, rejected);
    }
  }
  fprintf(stderr, "rx self test: %d/%d ok\n", total - bad, total);
  return bad;
}

int main() {
  const Remote rs[] = {{{0x2E, 0xA5}, 0xF8}, {{0x5F, 0x29}, 0xF4}, {{0x12, 0x34}, 0xF8}};
  const unsigned cases[][4] = {{0x7A, 2, 0x14, 0x14}, {0x7A, 2, 0x14, 0x00}, {0x00, 0, 0x01, 0x01},
                               {0xFF, 4, 0xC5, 0x05}, {0x41, 1, 0x09, 0x00}};
  for (const Remote &r : rs)
    for (auto &c : cases) {
      uint8_t mac[MAC_LEN], chips[CHIP_BYTES];
      buildMac(r, c[0], c[1], c[2], c[3], mac);
      buildChips(mac, chips);
      for (uint8_t x : mac) printf("%02X", x);
      printf(" ");
      for (uint8_t x : chips) printf("%02X", x);
      printf("\n");
    }
  return rxTests() ? 1 : 0;
}
