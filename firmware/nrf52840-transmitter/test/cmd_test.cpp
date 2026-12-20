// PC test of the transmitter's command handling: src/main.cpp built with test/stub (Arduino,
// radio and board stand-ins). Lines go in over the UART as the ESP32 sends them; the answers are
// read back from the UART output.
//   power cap, air-time cap, air-time budget ("err busy"), overlong lines, the combined
//   "send/hold ... SEQ*XX" line, checksums, strict numbers, rxcfg limits, ver, SoftDevice refusal,
//   radio timeout, USB that is not read, the firmware update through the command line
#include "stub/Arduino.h"
#include "stub/flash_sim.h"
#define setup app_setup
#define loop app_loop
#include "../src/main.cpp"
#undef setup
#undef loop

namespace stub {
extern int bursts;
extern uint64_t airUs;
extern bool sdOk, faultNext;
extern SimFlash flash;
extern uint32_t installSize;
}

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

// the ESP32's checksum: XOR of all bytes before '*'
static std::string withSum(const std::string &l) {
  char b[4];
  snprintf(b, sizeof b, "%02X", txlimit::checksum(l.c_str(), l.size()));
  return l + "*" + b;
}

// sends raw bytes on the UART, returns everything the nRF answered on the UART
static std::string uart(const std::string &bytes) {
  Serial1.out.clear();
  Serial1.in = (const uint8_t *)bytes.data();
  Serial1.n = bytes.size();
  Serial1.pos = 0;
  uartIn.poll(Serial1);
  return Serial1.out;
}
static std::string line(const std::string &l) { return uart(l + "\n"); }
static bool starts(const std::string &s, const char *p) { return s.rfind(p, 0) == 0; }
static bool has(const std::string &s, const char *p) { return s.find(p) != std::string::npos; }

static void fresh() {
  cfg = Config();
  cfg.nChans = txplan::defaultChans(cfg.chans);
  budget.reset();
  usbIn.len = uartIn.len = 0;
  usbIn.overflow = uartIn.overflow = false;
  stub::bursts = 0;
  stub::airUs = 0;
}

int main() {
  g_ms = 1000;
  app_setup();
  CHECK(sd.ok && radioOk, "setup");
  std::string r;

  // ---- ver
  fresh();
  r = line("ver");
  CHECK(starts(r, "ok ver fw " LUMARO_TX_FW_VERSION " proto 2 power-cap 0 dBm air-cap 11000 ms"), "ver: %s", r.c_str());

  // ---- power cap (default build: 0 dBm)
  fresh();
  CHECK(cfg.power == 0 && radio::power() == 0, "boot power %d", cfg.power);
  r = line("power 8");
  CHECK(starts(r, "err power: 0 -4 -8 -12 -16 -20 -40 (cap 0 dBm"), "power 8: %s", r.c_str());
  CHECK(radio::power() == 0, "power after refused 8");
  CHECK(starts(line("power 4"), "err power") && starts(line("power 1"), "err power"), "4 / 1 refused");
  CHECK(starts(line("power -4"), "ok power -4 dBm") && radio::power() == -4, "-4 accepted");
  CHECK(starts(line("power 0"), "ok power 0 dBm") && radio::power() == 0, "0 accepted");
  CHECK(!txlimit::validPower(8) && txlimit::validPower(0) && txlimit::clampPower(8) == 0 &&
            txlimit::clampPower(3) == 0 && txlimit::clampPower(-8) == -8, "validPower / clampPower");

  // ---- combined line: send/hold with the counter, checksum required
  fresh();
  r = line(withSum("send 14 2 5F29 F4 7B"));
  CHECK(starts(r, "ok sent seq 7B group 2 code 14 id 5F29 b12 F4"), "send+seq: %s", r.c_str());
  CHECK(cfg.seq == 0x7C && stub::bursts == 2, "seq after send %02X bursts %d", cfg.seq, stub::bursts);
  r = line(withSum("hold 11 2 3000 5F29 F4 C0"));
  CHECK(starts(r, "ok held seq C0-C2 group 2 code 11 id 5F29 b12 F4  hold 3000 ms"), "hold+seq: %s", r.c_str());
  CHECK(cfg.seq == 0xC3, "seq after hold %02X", cfg.seq);
  int before = stub::bursts;
  r = line("send 14 2 5F29 F4 7B");                                   // no checksum: refused
  CHECK(starts(r, "err checksum seq 7B") && stub::bursts == before, "seq form without checksum: %s", r.c_str());
  std::string bad = withSum("send 14 2 5F29 F4 7B");
  bad[5] = '5';                                                        // corrupted after the sum was made
  r = line(bad);
  CHECK(starts(r, "err checksum") && stub::bursts == before, "wrong checksum: %s", r.c_str());
  CHECK(starts(line("send 14 2 5F29 F4 7B*G1"), "err checksum") && starts(line("status*1"), "err checksum"),
        "malformed checksum");
  CHECK(starts(line(withSum("status")), "ok status"), "checksum on a plain command");
  CHECK(starts(line(withSum("send 14 2 5F29 F4 7B 00")), "err send: SEQ") && stub::bursts == before, "extra token");
  CHECK(starts(line(withSum("send 14 2 5F29 F4 7G")), "err send: SEQ"), "bad seq");
  // two lines merged by a lost newline: refused (checksum), nothing sent
  r = line(withSum("send 14 2 5F29 F4 7B") + withSum("send 05 2 5F29 F4 7C"));
  CHECK(starts(r, "err checksum") && stub::bursts == before, "merged lines: %s", r.c_str());
  // the plain forms work as before (console)
  r = line("seq 20");
  CHECK(starts(r, "ok seq 20"), "seq");
  r = line("send 05 2");
  CHECK(starts(r, "ok sent seq 20 group 2 code 05 id 2EA5 b12 F8"), "plain send: %s", r.c_str());
  r = line("hold 18 2 2000");
  CHECK(starts(r, "ok held seq 21-22 group 2 code 18"), "plain hold: %s", r.c_str());
  CHECK(starts(line("on"), "ok sent") && starts(line("goff 3"), "ok sent seq") , "on / goff");

  // ---- overlong lines are refused as a whole
  fresh();
  std::string longl = withSum("send 14 2 5F29 F4 7B") + std::string(200, ' ') + "x";
  r = line(longl);
  CHECK(starts(r, "err line too long (max 159 characters)") && stub::bursts == 0, "overlong: %s", r.c_str());
  r = line(std::string(159, 'a'));
  CHECK(starts(r, "err unknown command"), "159 chars are fine: %s", r.c_str());
  r = line("status");
  CHECK(starts(r, "ok status"), "next line after overlong works");

  // ---- strict numbers
  fresh();
  CHECK(starts(line("id 0x12"), "err id") && starts(line("id +123"), "err id") && starts(line("seq -1"), "err seq") &&
            starts(line("send 0x14"), "err send") && starts(line("group +2"), "err group") &&
            starts(line("hold 11 2 +2000"), "err hold") && starts(line("freqs 2404:+7"), "err freqs"),
        "prefixes / signs refused");
  CHECK(starts(line("id 5f29 f4"), "ok id 5F29 b12 F4") && starts(line("ams 140"), "ok status"), "plain numbers ok");
  CHECK(starts(line("bursts 1 2407 -75"), "ok bursts"), "negative decimal ok");

  // ---- rxcfg: more than 5 settings is an error, not a silent success
  r = line("rxcfg ble sfd 0 norm ble sfd");
  CHECK(starts(r, "err rxcfg: at most 5"), "rxcfg 6: %s", r.c_str());
  CHECK(starts(line("rxcfg ble sfd 0"), "ok status"), "rxcfg 3");

  // ---- air time per command
  fresh();
  line("ams 3000");
  line("bms 3000");
  r = line("send 14 2");                                                // 6 s tap: allowed
  CHECK(starts(r, "ok sent"), "6 s tap: %s", r.c_str());
  r = line(withSum("hold 11 2 10000 5F29 F4 10"));                      // 10 s + 3 s B: refused
  CHECK(starts(r, "err airtime seq 10: 13060 ms planned > 11000 ms") && stub::bursts == 2, "13 s: %s", r.c_str());
  line("bms 600");
  r = line(withSum("hold 11 2 10000 5F29 F4 10"));                      // the longest legitimate one
  CHECK(starts(r, "ok held seq 10-12"), "10 s hold: %s", r.c_str());
  CHECK(txlimit::plannedAirMs(140, 600, 0) == 770 && txlimit::plannedAirMs(140, 600, 10000) == 10660, "planned");

  // ---- air-time budget: 300 s per 600 s, refused before anything is sent
  fresh();
  int ok = 0, n = 0;
  uint32_t t0 = g_ms;
  for (; n < 40; n++) {
    r = line(withSum("hold 11 2 10000 5F29 F4 " + std::string(1, "0123456789ABCDEF"[n % 16]) + "0"));
    if (!starts(r, "ok held")) break;
    ok++;
  }
  // 10 600 ms (+ round allowance) each: 28 fit into 300 s
  CHECK(ok == 28, "holds before busy: %d", ok);
  CHECK(starts(r, "err busy seq ") && has(r, " retry ") && has(r, "per 600 s used)"), "busy: %s", r.c_str());
  int b0 = stub::bursts;
  CHECK(starts(line(withSum("send 14 2 5F29 F4 33")), "ok sent"), "a short tap still fits");
  unsigned long retry = 0;
  sscanf(r.c_str() + r.find(" retry ") + 7, "%lu", &retry);
  CHECK(retry > 0 && retry <= 600000, "retry %lu", retry);
  r = line(withSum("hold 11 2 10000 5F29 F4 44"));
  CHECK(starts(r, "err busy seq 44") && stub::bursts == b0 + 2, "still busy, nothing sent: %s", r.c_str());
  sscanf(r.c_str() + r.find(" retry ") + 7, "%lu", &retry);
  g_ms += retry + 10;
  r = line(withSum("hold 11 2 10000 5F29 F4 44"));
  CHECK(starts(r, "ok held seq 44"), "after the retry time: %s (%lu ms after the first)", r.c_str(), (unsigned long)(g_ms - t0));
  // the window really slides: long after, everything is free again
  g_ms += txlimit::AIR_WINDOW_MS + 1;
  CHECK(budget.used(g_ms) == 0, "window empty after 600 s: %lu", (unsigned long)budget.used(g_ms));

  // budget unit test: buckets, retry time, wrap of millis()
  {
    txlimit::AirBudget bg;
    uint32_t rt;
    uint32_t t = 0xFFFFFFFFu - 5000;                                    // just before millis() wraps
    CHECK(bg.allow(t, 11000, rt), "empty budget");
    bg.spend(t, txlimit::AIR_BUDGET_MS - 1000);
    CHECK(!bg.allow(t + 100, 2000, rt) && rt > 0, "full");
    CHECK(bg.allow(t + 100, 1000, rt), "exactly full is ok");
    bg.reset();
    bg.spend(1000, 100000);
    bg.spend(200000, 100000);
    bg.spend(400000, 100000);
    CHECK(bg.used(400000) == 300000, "used %lu", (unsigned long)bg.used(400000));
    CHECK(!bg.allow(400000, 50000, rt) && rt == 600000 - 400000, "retry when the first bucket leaves: %lu",
          (unsigned long)rt);
    CHECK(bg.allow(400000 + rt, 50000, rt), "fits after the retry time");
  }

  // ---- SoftDevice mismatch: nothing is sent
  fresh();
  stub::sdOk = false;
  sd = board::softdeviceCheck();
  stub::sdOk = true;                                                    // (the stub aborts if burst is called while false)
  bool keep = stub::sdOk;
  stub::sdOk = false;
  r = line(withSum("send 14 2 5F29 F4 55"));
  CHECK(starts(r, "err softdevice seq 55") && stub::bursts == 0, "softdevice: %s", r.c_str());
  CHECK(starts(line("on"), "err softdevice"), "plain on refused too");
  CHECK(has(line("status"), "SOFTDEVICE MISMATCH"), "status shows it");
  stub::sdOk = keep;
  sd = board::softdeviceCheck();

  // ---- radio timeout during a burst: clear error with the seq
  fresh();
  stub::faultNext = true;
  r = line(withSum("send 14 2 5F29 F4 66"));
  CHECK(starts(r, "err radio timeout seq 66"), "radio timeout: %s", r.c_str());
  CHECK(starts(line(withSum("send 14 2 5F29 F4 67")), "ok sent seq 67"), "works again after the reset");

  // ---- a PC that keeps the USB port open without reading: UART answers still come
  fresh();
  Serial.room = 0;
  Serial.out.clear();
  r = line("status");
  CHECK(starts(r, "ok status") && Serial.out.empty() && usbStalled, "USB full: UART still answered");
  Serial.room = 1 << 20;
  line("status");
  CHECK(starts(Serial.out, "ok status") && !usbStalled, "USB resumes");

  // ---- firmware update over the UART (details in fwupdate_test.cpp)
  fresh();
  r = line("ver");
  CHECK(has(r, " fwupdate 1\n"), "ver announces the update: %s", r.c_str());
  r = line("fw info");
  CHECK(starts(r, "ok fw info update 1 board " LUMARO_TX_BOARD " fw " LUMARO_TX_FW_VERSION) && has(r, "state idle: ok"),
        "fw info: %s", r.c_str());
  CHECK(starts(line("FW INFO"), "ok fw info"), "upper case works too");
  CHECK(starts(line("fwx"), "err unknown command 'fwx'"), "fwx is not fw");
  {
    std::vector<uint8_t> img(6000);
    for (size_t i = 0; i < img.size(); i++) img[i] = (uint8_t)(i * 7 + 3);
    uint32_t sp = fwupdate::RAM_END, reset = fwupdate::APP_START + 0x101;
    memcpy(&img[0], &sp, 4);
    memcpy(&img[4], &reset, 4);
    fwupdate::ImageInfo in = fwupdate::IMAGE_INFO;
    strcpy(in.version, "9.9.9");
    memcpy(&img[0x200], &in, sizeof in);
    char b[200];
    snprintf(b, sizeof b, "fw begin %u %08x 9.9.9", (unsigned)img.size(), fwupdate::crc32(img.data(), img.size()));
    CHECK(starts(line(b), "err fw begin: needs the *XX checksum"), "fw begin needs the checksum");
    CHECK(starts(line(withSum(b)), "ok fw begin size 6000"), "fw begin");
    r = line(withSum("send 14 2 5F29 F4 70"));
    CHECK(starts(r, "err fw update open seq 70") && stub::bursts == 0, "no sending during an update: %s", r.c_str());
    CHECK(starts(line("on"), "err fw update open"), "plain on refused too");
    for (size_t off = 0; off < img.size(); off += fwupdate::CHUNK) {
      int n = (int)std::min<size_t>(fwupdate::CHUNK, img.size() - off);
      int k = snprintf(b, sizeof b, "fw data %x ", (unsigned)off);
      for (int i = 0; i < n; i++) k += snprintf(b + k, sizeof b - k, "%02X", img[off + i]);
      snprintf(b + k, sizeof b - k, " %04X", fwupdate::crc16(&img[off], n));
      std::string l = withSum(b);
      CHECK(l.size() <= 159, "data line fits the line limit (%zu)", l.size());
      r = line(l);
      if (!starts(r, "ok fw data")) { CHECK(false, "data %zx: %s", off, r.c_str()); break; }
    }
    CHECK(starts(line(withSum("fw end")), "ok fw verified version 9.9.9 size 6000"), "fw end");
    r = line(withSum("fw install"));
    CHECK(starts(r, "ok fw install version 9.9.9") && stub::installSize == 6000, "fw install: %s", r.c_str());
    CHECK(!memcmp(&stub::flash.mem[fwupdate::APP_START], img.data(), img.size()), "image copied over the app");
    // a new update, left open: sending works again after the timeout
    CHECK(starts(line(withSum("fw begin 6000 00000000 9.9.9")), "ok fw begin"), "begin again");
    g_ms += fwupdate::TIMEOUT_MS + 10;
    Serial1.out.clear();
    app_loop();
    CHECK(starts(Serial1.out, "err fw: no update command for 30 s"), "timeout: %s", Serial1.out.c_str());
    CHECK(starts(line(withSum("send 14 2 5F29 F4 71")), "ok sent seq 71"), "sending again after the timeout");
    CHECK(starts(line(withSum("fw begin 6000 00000000 9.9.9")), "ok fw begin") && starts(line("fw abort"), "ok fw abort"),
          "abort");
    CHECK(starts(line(withSum("send 14 2 5F29 F4 72")), "ok sent seq 72"), "sending again after abort");
  }

  fprintf(stderr, "command tests: %s\n", fails ? "FAIL" : "ok");
  return fails ? 1 : 0;
}
