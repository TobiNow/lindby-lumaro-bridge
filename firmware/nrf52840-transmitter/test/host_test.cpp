// PC test.
// stdout: one line per frame "ID B12 SEQ GROUP B9 B10 K PRE MAC CHIPS" (hex, PRE decimal);
//         tools/check_frame.py rebuilds each frame with the independent Python implementation.
// stderr + exit code: self tests (receive path, band constant K, captured frames, txplan).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/lumaro_frame.h"
#include "../src/txlimit.h"
#include "../src/txplan.h"
using namespace lumaro;

static int fails = 0;
#define CHECK(cond, ...)                                    \
  do {                                                      \
    if (!(cond)) {                                          \
      fails++;                                              \
      fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);  \
      fprintf(stderr, __VA_ARGS__);                         \
      fprintf(stderr, "\n");                                \
    }                                                       \
  } while (0)

static int rxTests() {
  int bad = 0, total = 0;
  uint8_t sync[RX_SYNC_BYTES];
  rxSync(sync);
  srand(1);
  const uint8_t ks[3] = {K_2404, K_2442, K_2472};
  for (int t = 0; t < 2000; t++) {
    Remote r = {{(uint8_t)rand(), (uint8_t)rand()}, (uint8_t)rand()};
    uint8_t mac[MAC_LEN], chips[CHIP_BYTES], got[MAC_LEN];
    buildMac(r, rand(), rand() % 5, rand(), rand(), ks[t % 3], mac);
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
    bool ok = decodeRx(noisy, got, 4) && !memcmp(got, mac, MAC_LEN) && checksumK(got) == ks[t % 3];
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
  fprintf(stderr, "rx self test: %d/%d ok (incl. K read back from the received frame)\n", total - bad, total);
  return bad;
}

static void bandTests() {
  // defaultK: measured pairs and the rule for other frequencies
  const struct { uint16_t mhz; uint8_t k; } dk[] = {
      {2404, 0x56}, {2407, 0x56}, {2442, 0x7C}, {2445, 0x7C}, {2472, 0x9A}, {2475, 0x9A},
      {2400, 0x52}, {2410, 0x5C}, {2483, 0xA5}};
  for (auto &d : dk) CHECK(defaultK(d.mhz) == d.k, "defaultK(%u) = %02X, want %02X", d.mhz, defaultK(d.mhz), d.k);

  // captured: remote 1, seq 60, group 0, C1 01 -> byte 11 = 51 / 77 / 95 (freq log 2026-12-18)
  const Remote r1 = {{0x2E, 0xA5}, 0xF8};
  const struct { uint16_t mhz; uint8_t b11; } cap[] = {
      {2404, 0x51}, {2407, 0x51}, {2442, 0x77}, {2445, 0x77}, {2472, 0x95}, {2475, 0x95}};
  for (auto &c : cap) {
    uint8_t mac[MAC_LEN];
    buildMac(r1, 0x60, 0, 0xC1, 0x01, defaultK(c.mhz), mac);
    CHECK(mac[11] == c.b11, "captured frame %u MHz: b11 %02X, want %02X", c.mhz, mac[11], c.b11);
    CHECK(checksumK(mac) == defaultK(c.mhz), "checksumK round trip %u MHz", c.mhz);
  }

  // preamble length: frame length and position of the SFD
  for (int pre = 1; pre <= MAX_PRE_SYMBOLS; pre++) {
    uint8_t mac[MAC_LEN], chips[MAX_CHIP_BYTES];
    buildMac(r1, 0x60, 0, 0xC1, 0x01, K_2472, mac);
    int len = buildChips(mac, chips, pre);
    uint8_t ref[CHIP_BYTES];
    buildChips(mac, ref);
    CHECK(len == symbolsFor(pre) * 4, "pre %d: %d bytes", pre, len);
    // everything from the last preamble symbol on is identical to the default frame
    CHECK(!memcmp(chips + 4 * (pre - 1), ref + 4 * (PRE_SYMBOLS - 1), CHIP_BYTES - 4 * (PRE_SYMBOLS - 1)),
          "pre %d: frame body differs", pre);
  }
  fprintf(stderr, "band/preamble tests: %s\n", fails ? "FAIL" : "ok");
}

static void txplanTests() {
  int before = fails;
  using namespace txplan;
  Chan c[MAX_CHANS];
  int n = defaultChans(c);
  CHECK(n == 6, "default list has %d entries", n);
  Plan p;
  makePlan(c, n, p);
  CHECK(p.nSlots == 6 && p.nBands == 3, "default plan %d slots %d bands", p.nSlots, p.nBands);
  for (int i = 0; i < p.nSlots; i++)
    CHECK(p.bandK[p.band[i]] == defaultK(p.mhz[i]), "slot %d band K", i);
  CHECK(p.band[0] == p.band[1] && p.band[2] == p.band[3] && p.band[4] == p.band[5] &&
            p.band[0] != p.band[2] && p.band[2] != p.band[4], "pairs share a buffer");

  // subset: only 2407 -> one slot, one band
  for (int i = 0; i < n; i++) c[i].use = c[i].mhz == 2407;
  makePlan(c, n, p);
  CHECK(p.nSlots == 1 && p.nBands == 1 && p.mhz[0] == 2407 && p.bandK[0] == 0x56, "only 2407");
  for (int i = 0; i < n; i++) c[i].use = false;
  makePlan(c, n, p);
  CHECK(p.nSlots == 0 && p.nBands == 0, "empty subset");

  // parsing "M" and "M:K"
  Chan x;
  CHECK(parseChan("2404", x) && x.mhz == 2404 && x.k == 0x56 && x.use, "parse 2404");
  CHECK(parseChan("2407:7c", x) && x.mhz == 2407 && x.k == 0x7C, "parse 2407:7c");
  CHECK(parseChan("2410", x) && x.k == 0x5C, "parse 2410 (rule)");
  CHECK(!parseChan("2399", x) && !parseChan("2484", x) && !parseChan("24a4", x) && !parseChan("2404:", x) &&
            !parseChan("2404:100", x) && !parseChan("", x) && !parseChan(nullptr, x), "reject malformed");
  // a custom mapping: both 2404 and 2407 with K 7C -> one band
  Chan m[2];
  parseChan("2404:7C", m[0]);
  parseChan("2407:7C", m[1]);
  makePlan(m, 2, p);
  CHECK(p.nSlots == 2 && p.nBands == 1 && p.bandK[0] == 0x7C, "custom mapping");
  char buf[12];
  formatChan(m[0], buf, sizeof buf);
  CHECK(!strcmp(buf, "2404:7C"), "format %s", buf);

  // transmit range 2402-2480 MHz (the ~1 MHz wide signal stays inside 2400.0-2483.5 MHz)
  Chan t;
  CHECK(!parseChan("2401", t) && !parseChan("2481", t), "TX: 2401 and 2481 MHz rejected");
  CHECK(parseChan("2402", t) && t.mhz == 2402 && parseChan("2480", t) && t.mhz == 2480,
        "TX: 2402 and 2480 MHz accepted");
  CHECK(!parseChan("2400", t) && !parseChan("2483", t), "TX: band edges 2400 and 2483 MHz rejected");
  CHECK(!txFreqOk(2401) && !txFreqOk(2481) && txFreqOk(2402) && txFreqOk(2480), "TX: txFreqOk");

  // survey specs
  uint16_t f[84];
  int k = addFreqSpec("2401-2411", f, 0, 84);
  CHECK(k == 11 && f[0] == 2401 && f[10] == 2411, "range");
  k = addFreqSpec("2404", f, k, 84);
  CHECK(k == 11, "duplicate ignored");
  k = addFreqSpec("2475", f, k, 84);
  CHECK(k == 12 && f[11] == 2475, "single");
  CHECK(addFreqSpec("2411-2401", f, k, 84) < 0 && addFreqSpec("2399-2401", f, k, 84) < 0 &&
            addFreqSpec("x", f, k, 84) < 0, "reject malformed spec");
  CHECK(addFreqSpec("2400-2483", f, 0, 84) == 84 && addFreqSpec("2400-2483", f, 0, 83) < 0, "limit");
  fprintf(stderr, "txplan tests: %s\n", fails == before ? "ok" : "FAIL");
}

static void txlimitTests() {
  int before = fails;
  using namespace txlimit;
  long v;
  // strict numbers: digits of the base only
  CHECK(parseNum("7b", 16, 0, 255, v) && v == 0x7B && parseNum("2404", 10, 2400, 2483, v) && v == 2404, "plain");
  CHECK(parseNum("-40", 10, -40, 8, v) && v == -40, "negative decimal");
  CHECK(!parseNum("0x12", 16, 0, 0xFFFF, v) && !parseNum("+5", 16, 0, 255, v) && !parseNum(" 5", 16, 0, 255, v) &&
            !parseNum("-5", 16, -255, 255, v) && !parseNum("5 ", 10, 0, 9, v) && !parseNum("", 10, 0, 9, v) &&
            !parseNum("-", 10, -9, 9, v) && !parseNum("1234567890", 10, 0, 2000000000, v) &&
            !parseNum(nullptr, 10, 0, 9, v),
        "refused: 0x, +, spaces, sign in hex, empty, too long");
  CHECK(!parseNum("256", 10, 0, 255, v), "range");
  // checksum
  char l1[] = "send 14 2 5F29 F4 7B*3C";
  uint8_t x = checksum("send 14 2 5F29 F4 7B", 20);
  snprintf(l1 + 21, 3, "%02X", x);
  CHECK(stripChecksum(l1) == 1 && !strcmp(l1, "send 14 2 5F29 F4 7B"), "checksum ok: %s", l1);
  char l2[] = "send 14 2 5F29 F4 7B*00";
  if (x == 0) l2[22] = '1';
  CHECK(stripChecksum(l2) == -1, "wrong checksum");
  char l3[] = "status", l4[] = "status*1", l5[] = "status*1g", l6[] = "status*123";
  CHECK(stripChecksum(l3) == 0 && stripChecksum(l4) == -1 && stripChecksum(l5) == -1 && stripChecksum(l6) == -1,
        "none / malformed");
  // power cap (default build: 0 dBm)
  char pl[64];
  powerList(pl, sizeof pl);
  CHECK(TX_POWER_CAP_DBM == 0 && !strcmp(pl, "0 -4 -8 -12 -16 -20 -40"), "power list %s", pl);
  CHECK(!validPower(8) && !validPower(2) && validPower(0) && !validPower(1) && clampPower(8) == 0, "power cap");
  CHECK(plannedAirMs(140, 600, 10000) <= AIR_CMD_MAX_MS && plannedAirMs(140, 3000, 10000) > AIR_CMD_MAX_MS,
        "longest legitimate command fits the cap, 10 s + 3 s B does not");
  fprintf(stderr, "txlimit tests: %s\n", fails == before ? "ok" : "FAIL");
}

int main() {
  const Remote rs[] = {{{0x2E, 0xA5}, 0xF8}, {{0x5F, 0x29}, 0xF4}, {{0x12, 0x34}, 0xF8}};
  const unsigned cases[][4] = {{0x7A, 2, 0x14, 0x14}, {0x7A, 2, 0x14, 0x00}, {0x00, 0, 0x01, 0x01},
                               {0xFF, 4, 0xC5, 0x05}, {0x41, 1, 0x09, 0x00}, {0x60, 0, 0xC1, 0x01}};
  const uint8_t ks[] = {K_2404, K_2442, K_2472, 0x00, 0xFF};
  const int pres[] = {8, 1, 16, 24};
  for (const Remote &r : rs)
    for (auto &c : cases)
      for (uint8_t k : ks)
        for (int pre : pres) {
          if (pre != 8 && k != K_2472) continue;          // other lengths: one band is enough
          uint8_t mac[MAC_LEN], chips[MAX_CHIP_BYTES];
          buildMac(r, c[0], c[1], c[2], c[3], k, mac);
          int len = buildChips(mac, chips, pre);
          printf("%02X%02X %02X %02X %u %02X %02X %02X %d ", r.id[0], r.id[1], r.b12, c[0], c[1], c[2], c[3], k, pre);
          for (uint8_t x : mac) printf("%02X", x);
          printf(" ");
          for (int i = 0; i < len; i++) printf("%02X", chips[i]);
          printf("\n");
        }
  int rxBad = rxTests();
  bandTests();
  txplanTests();
  txlimitTests();
  return (rxBad || fails) ? 1 : 0;
}
