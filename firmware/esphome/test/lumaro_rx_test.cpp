// PC test for lumaro_rx.h (the nRF24 receive logic of the ESP32):
//  1. anchors equal the Python reference (tools/nrf24-scanner/remote_id.py)
//  2. the window decoder equals the Python decoder on 4000 recorded packets (rx_vectors.txt)
//  3. end to end with an emulated nRF24: frames are built with the transmitter's frame code
//     (firmware/nrf52840-transmitter/src/lumaro_frame.cpp); wherever the 40 address chips match the
//     chip stream exactly, the following 256 chips become a window, as the nRF24 delivers them.
//     Normal reception (one report per press, echo marking, other remotes ignored) and learning an
//     unknown remote (ID, byte 12, group) from taps, also with bit errors.
// Build: g++ -std=c++17 -I.. lumaro_rx_test.cpp ../../nrf52840-transmitter/src/lumaro_frame.cpp
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "../lumaro_rx.h"
#include "../../nrf52840-transmitter/src/lumaro_frame.h"

static int bad = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)

static std::string hex(const uint8_t *b, int n) {
  std::string s;
  char t[3];
  for (int i = 0; i < n; i++) { snprintf(t, 3, "%02X", b[i]); s += t; }
  return s;
}
static int hexval(char c) { return c <= '9' ? c - '0' : (c & ~0x20) - 'A' + 10; }

// ---- emulated nRF24 -----------------------------------------------------------------------------
struct Air {                       // one frame on air
  std::vector<uint8_t> chips;      // on-air chip stream, MSB first
};
static int bit(const std::vector<uint8_t> &c, int i) { return (c[i / 8] >> (7 - i % 8)) & 1; }

static Air frame(uint16_t id, uint8_t b12, uint8_t seq, uint8_t group, uint8_t b9, uint8_t b10, int mhz = 2475) {
  lumaro::Remote r = {{(uint8_t)(id >> 8), (uint8_t)id}, b12};
  uint8_t mac[lumaro::MAC_LEN];
  lumaro::buildMac(r, seq, group, b9, b10, lumaro_rx::band_k(mhz), mac);
  Air a;
  a.chips.resize(lumaro::MAX_CHIP_BYTES);
  int n = lumaro::buildChips(mac, a.chips.data(), 8);
  a.chips.resize(n);
  return a;
}

// all windows the nRF24 would deliver for this frame with the logic's current addresses
static int deliver(lumaro_rx::Logic &L, const Air &a, uint32_t ms, std::vector<lumaro_rx::Press> &out,
                   unsigned *rng = nullptr, int errs = 0) {
  uint8_t addr[2][5];
  int np = L.addresses(addr);
  int nb = a.chips.size() * 8, got = 0;
  for (int p = 0; p < np; p++)
    for (int o = 0; o + 40 + 256 <= nb; o++) {
      bool m = true;
      for (int i = 0; i < 40 && m; i++) m = bit(a.chips, o + i) == ((addr[p][i / 8] >> (7 - i % 8)) & 1);
      if (!m) continue;
      uint8_t pay[32] = {0};
      for (int i = 0; i < 256; i++)
        if (bit(a.chips, o + 40 + i)) pay[i / 8] |= 0x80 >> (i % 8);
      for (int e = 0; e < errs; e++) {          // chip errors (the decoder allows 3 per symbol)
        *rng = *rng * 1103515245u + 12345u;
        int i = (*rng >> 8) % 256;
        pay[i / 8] ^= 0x80 >> (i % 8);
      }
      lumaro_rx::Window w;
      w.pipe = p;
      w.ms = ms;
      lumaro_rx::decode(addr[p][4], pay, w.nib);
      lumaro_rx::Press pr;
      if (L.feed(w, pr)) out.push_back(pr);
      got++;
    }
  return got;
}

// one tap / hold like the remote: A frames (b10 = code) then B frames (b10 = 00); 8 ms per frame
static uint32_t tap(lumaro_rx::Logic &L, uint32_t ms, uint16_t id, uint8_t b12, uint8_t seq, uint8_t group,
                    uint8_t b9, std::vector<lumaro_rx::Press> &out, int nA = 17, int nB = 70, unsigned *rng = nullptr,
                    int errs = 0) {
  Air A = frame(id, b12, seq, group, b9, b9 & 0x3F), B = frame(id, b12, seq, group, b9, 0);
  for (int i = 0; i < nA; i++, ms += 8) { L.tick(ms); deliver(L, A, ms, out, rng, errs); }
  for (int i = 0; i < nB; i++, ms += 8) { L.tick(ms); deliver(L, B, ms, out, rng, errs); }
  return ms + 300;
}

int main() {
  // ---- 1. anchors
  uint8_t a[5];
  lumaro_rx::anchor(0x2, 0x5, a);
  CHECK(hex(a, 5) == "D9C0EF5CF5");          // remote 1 (2EA5), Python ANCHORS
  lumaro_rx::anchor(0x5, 0x9, a);
  CHECK(hex(a, 5) == "F5CD9C0F63");          // remote 2 (5F29)
  lumaro_rx::anchor(0x0, 0x9, a);
  CHECK(hex(a, 5) == "C0EF5CD963");          // header (byte 3 high, byte 4 low)

  // ---- 2. decoder vs. Python on recorded packets
  FILE *f = fopen("rx_vectors.txt", "r");
  if (!f) f = fopen("test/rx_vectors.txt", "r");
  if (!f) f = fopen("firmware/esphome/test/rx_vectors.txt", "r");
  int nvec = 0, nsame = 0;
  if (f) {
    char line[256];
    while (fgets(line, sizeof line, f)) {
      if (line[0] == '#') continue;
      char ad[16], pl[80], py[16];
      if (sscanf(line, "%15s %79s %15s", ad, pl, py) != 3) continue;
      uint8_t pay[32];
      for (int i = 0; i < 32; i++) pay[i] = hexval(pl[2 * i]) << 4 | hexval(pl[2 * i + 1]);
      int8_t nib[8];
      lumaro_rx::decode(hexval(ad[8]) << 4 | hexval(ad[9]), pay, nib);
      std::string s;
      for (int i = 0; i < 8; i++) s += nib[i] < 0 ? '?' : "0123456789ABCDEF"[nib[i]];
      nvec++;
      nsame += s == py;
    }
    fclose(f);
  }
  CHECK(nvec >= 1000 && nsame == nvec);

  // ---- 3a. normal reception
  std::vector<lumaro_rx::Press> got;
  {
    lumaro_rx::Logic L(2475);
    uint16_t ids[2] = {0x2EA5, 0x5F29};
    L.set_known(ids, 2);
    uint32_t ms = 1000;
    ms = tap(L, ms, 0x5F29, 0xF4, 0x40, 2, 0x05, got);           // remote 2: G2 ON
    CHECK(got.size() == 1);
    if (got.size() == 1)
      CHECK(got[0].id == 0x5F29 && got[0].seq == 0x40 && got[0].group == 2 && got[0].code == 0x05 && !got[0].ours);
    got.clear();
    L.note_sent(0x2EA5, 0x50, 0x50, ms);                         // our own tap as remote 1 -> echo
    ms = tap(L, ms, 0x2EA5, 0xF8, 0x50, 2, 0x14, got);
    CHECK(got.size() == 1 && got[0].ours && got[0].code == 0x14);
    got.clear();
    ms = tap(L, ms, 0x2EA5, 0xF8, 0x51, 3, 0x11, got);           // remote 1: "+" with group 3 selected
    CHECK(got.size() == 1 && !got[0].ours && got[0].group == 3 && got[0].code == 0x11);
    got.clear();
    ms = tap(L, ms, 0x1234, 0xF0, 0x10, 1, 0x0C, got);           // unknown remote: ignored
    CHECK(got.empty());
    // hold: 3 stages, each a new counter (only the last one has B frames)
    got.clear();
    Air s1 = frame(0x2EA5, 0xF8, 0x60, 2, 0x11, 0x11), s2 = frame(0x2EA5, 0xF8, 0x61, 2, 0x91, 0x11),
        s3 = frame(0x2EA5, 0xF8, 0x62, 2, 0xD1, 0x11);
    // the main loop's clock may lag the packets' time stamps by a few ms (tick(ms - 5)): must not end the hold
    for (int i = 0; i < 35; i++, ms += 8) { deliver(L, s1, ms, got); L.tick(ms - 5); }
    for (int i = 0; i < 270; i++, ms += 8) { deliver(L, s2, ms, got); L.tick(ms - 5); }
    for (int i = 0; i < 100; i++, ms += 8) { deliver(L, s3, ms, got); L.tick(ms - 5); }
    CHECK(got.size() == 3 && got[0].code == 0x11 && got[1].code == 0x91 && got[2].code == 0xD1);
    {
      // hold end: first frame .. last frame (405 frames x 8 ms) minus the B tail
      lumaro_rx::HoldEnd h = {};
      CHECK(!L.hold_end(h));                                     // still within the gap
      L.tick(ms + 400);
      CHECK(L.hold_end(h) && h.id == 0x2EA5 && h.code == 0x11 && h.group == 2 && !h.ours);
      uint32_t want = 404 * 8 - lumaro_rx::Logic::HOLD_B_TAIL_MS;
      CHECK(h.ms >= want - 10 && h.ms <= want + 10);
      CHECK(!L.hold_end(h));                                     // reported once
      ms += 500;
      // taps give no hold end; two taps of the same button are two presses
      got.clear();
      ms = tap(L, ms, 0x2EA5, 0xF8, 0x63, 0, 0x18, got);
      ms = tap(L, ms, 0x2EA5, 0xF8, 0x64, 0, 0x18, got);
      L.tick(ms + 400);
      CHECK(got.size() == 2 && !L.hold_end(h));
      ms += 500;
      // a short hold released in stage 2 (1.0 s), and our own hold is marked
      L.note_sent(0x2EA5, 0x65, 0x66, ms);
      Air o1 = frame(0x2EA5, 0xF8, 0x65, 2, 0x12, 0x12), o2 = frame(0x2EA5, 0xF8, 0x66, 2, 0x92, 0x12);
      for (int i = 0; i < 37; i++, ms += 8) deliver(L, o1, ms, got);
      for (int i = 0; i < 169; i++, ms += 8) deliver(L, o2, ms, got);   // 0.3..1.0 s + B tail
      L.tick(ms + 400);
      CHECK(L.hold_end(h) && h.ours && h.code == 0x12 && h.ms >= 980 && h.ms <= 1000);
      ms += 500;
      // one misread frame (other code) in the middle of a hold does not split it
      Air m1 = frame(0x2EA5, 0xF8, 0x67, 0, 0x11, 0x11), m2 = frame(0x2EA5, 0xF8, 0x68, 0, 0x91, 0x11),
          glitch = frame(0x2EA5, 0xF8, 0x68, 0, 0x92, 0x12);
      for (int i = 0; i < 37; i++, ms += 8) { deliver(L, m1, ms, got); L.tick(ms); }
      for (int i = 0; i < 200; i++, ms += 8) { deliver(L, i == 50 ? glitch : m2, ms, got); L.tick(ms); }
      CHECK(!L.hold_end(h));
      L.tick(ms + 400);
      uint32_t want2 = 236 * 8 - lumaro_rx::Logic::HOLD_B_TAIL_MS;
      CHECK(L.hold_end(h) && !h.ours && h.code == 0x11 && h.ms >= want2 - 10 && h.ms <= want2 + 10 && !L.hold_end(h));
      ms += 500;
    }
    // with bit errors (up to 12 chip errors per 256-chip window)
    got.clear();
    unsigned rng = 7;
    ms = tap(L, ms, 0x5F29, 0xF4, 0x41, 2, 0x14, got, 17, 70, &rng, 12);
    CHECK(got.size() == 1 && got[0].code == 0x14);
    // more than 2 remotes: rotation still catches every press
    uint16_t four[4] = {0x2EA5, 0x5F29, 0x3C71, 0x9B4E};   // (IDs like 1111 can match inside other frames)
    L.set_known(four, 4);
    got.clear();
    for (int r = 0; r < 4; r++) ms = tap(L, ms, four[r], 0xF8, 0x70 + r, 1, 0x0C, got);
    CHECK(got.size() == 4);
  }

  // ---- 3b. learning an unknown remote
  struct Case { uint16_t id; uint8_t b12; uint8_t group_byte; uint8_t code; int errs; int want_group; };
  const Case cases[] = {
      {0x7A13, 0xF2, 0, 0x06, 0, 3},        // G3 ON (group from the button)
      {0x5F29, 0xF4, 2, 0x05, 0, 2},        // remote 2, G2 ON
      {0x2EA5, 0xF8, 2, 0x01, 0, 2},        // ON with group 2 selected (group from byte 8)
      {0xC0DE, 0x00, 4, 0x08, 10, 4},       // G4 OFF, with chip errors
      {0x0B29, 0x9A, 1, 0x0C, 0, 1},        // ID equal to the header bytes 3-4
  };
  for (const Case &c : cases) {
    lumaro_rx::Logic L(2475);
    uint16_t ids[1] = {0x2EA5};
    L.set_known(ids, 1);
    L.start_learn(0);
    lumaro_rx::Learned res = {};
    bool ok = false;
    uint32_t ms = 10;
    unsigned rng = c.id;
    int taps = 0;
    for (uint8_t seq = 0x30; taps < 12 && !ok; seq++, taps++) {
      ms = tap(L, ms, c.id, c.b12, seq, c.group_byte, c.code, got, 17, 70, &rng, c.errs);
      ok = L.learn_result(res);
    }
    CHECK(ok);
    if (ok) CHECK(res.id == c.id && res.b12 == c.b12 && res.group == c.want_group && res.code == c.code);
    if (!ok || taps > 6) printf("learn %04X: %s after %d taps (stage %d)\n", c.id, ok ? "ok" : "FAILED", taps, L.learn_stage());
    CHECK(!L.learning());
  }
  // ON with no group selected: group unknown -> keeps waiting, then times out
  {
    lumaro_rx::Logic L(2475);
    L.start_learn(0);
    lumaro_rx::Learned res;
    uint32_t ms = 10;
    for (uint8_t seq = 0; seq < 8; seq++) ms = tap(L, ms, 0x4444, 0xF1, seq, 0, 0x01, got);
    CHECK(!L.learn_result(res) && L.learning());
    L.tick(lumaro_rx::Logic::LEARN_TIMEOUT_MS + 100);
    CHECK(!L.learning() && L.learn_failed());
  }
  printf("rx test: anchors ok, decoder = Python on %d/%d recorded packets, reception and learning %s\n", nsame, nvec,
         bad ? "FAILED" : "ok");
  return bad ? 1 : 0;
}
