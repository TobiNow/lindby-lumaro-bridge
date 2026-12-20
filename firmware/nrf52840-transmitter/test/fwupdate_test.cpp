// PC test of the firmware update over the serial line (src/fwupdate.cpp) on a simulated flash:
//   CRCs, the whole command sequence, repeated / wrong / corrupt chunks, every check of "fw end"
//   and "fw install", the blocking conditions, the timeout, and the copy with a power cut after
//   every single flash operation (the bootloader must either see no application or the complete
//   new one).
// g++ -std=c++17 -Wall -Wextra -Werror test/fwupdate_test.cpp src/fwupdate.cpp src/txlimit.cpp
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "../src/fwupdate.h"
#include "../src/txlimit.h"
#include "stub/flash_sim.h"

using namespace fwupdate;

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

static bool starts(const std::string &s, const char *p) { return s.rfind(p, 0) == 0; }
static bool has(const std::string &s, const char *p) { return s.find(p) != std::string::npos; }

static uint32_t now = 1000;
static Action lastAction;
static std::string cmd(Updater &u, const std::string &l, bool checked = true) {
  std::vector<char> b(l.begin(), l.end());
  b.push_back(0);
  char r[200];
  lastAction = u.command(b.data(), checked, now, r, sizeof r);
  now += 10;
  return r;
}

// an image as the build makes it: vector table, code, the descriptor somewhere inside
static std::vector<uint8_t> makeImage(uint32_t size, const char *version, int cap = txlimit::TX_POWER_CAP_DBM,
                                      const char *board = LUMARO_TX_BOARD, uint32_t seed = 1) {
  std::vector<uint8_t> img(size);
  for (uint32_t i = 0; i < size; i++) {
    seed = seed * 1103515245 + 12345;
    img[i] = (uint8_t)(seed >> 16);
  }
  uint32_t sp = RAM_END, reset = APP_START + 0x201;
  memcpy(&img[0], &sp, 4);
  memcpy(&img[4], &reset, 4);
  ImageInfo in = IMAGE_INFO;
  memset(in.version, 0, sizeof in.version);
  strncpy(in.version, version, sizeof in.version - 1);
  memset(in.board, 0, sizeof in.board);
  strncpy(in.board, board, sizeof in.board - 1);
  in.powerCapDbm = cap;
  memcpy(&img[0x400], &in, sizeof in);
  return img;
}

static std::string hex(const uint8_t *d, int n) {
  std::string s;
  char b[3];
  for (int i = 0; i < n; i++) { snprintf(b, sizeof b, "%02x", d[i]); s += b; }
  return s;
}
static std::string dataLine(const std::vector<uint8_t> &img, uint32_t off) {
  int n = (int)(img.size() - off < (size_t)CHUNK ? img.size() - off : CHUNK);
  char h[16];
  snprintf(h, sizeof h, " %04x", crc16(&img[off], n));
  char o[16];
  snprintf(o, sizeof o, "data %x ", off);
  return o + hex(&img[off], n) + h;
}
static std::string beginLine(const std::vector<uint8_t> &img, const char *version) {
  char b[80];
  snprintf(b, sizeof b, "begin %u %08x %s", (unsigned)img.size(), crc32(img.data(), img.size()), version);
  return b;
}
// begin + all data; returns the last answer
static std::string sendAll(Updater &u, const std::vector<uint8_t> &img, const char *version) {
  std::string r = cmd(u, beginLine(img, version));
  if (!starts(r, "ok fw begin")) return r;
  for (uint32_t off = 0; off < img.size(); off += CHUNK) {
    r = cmd(u, dataLine(img, off));
    if (!starts(r, "ok fw data")) return r;
  }
  return r;
}
static bool appIs(SimFlash &f, const std::vector<uint8_t> &img) {
  return !memcmp(&f.mem[APP_START], img.data(), img.size());
}

static void crcTests() {
  const uint8_t s[] = "123456789";
  CHECK(crc32(s, 9) == 0xCBF43926, "crc32 check value");
  CHECK(crc16(s, 9) == 0x29B1, "crc16 CCITT-FALSE check value");
  CHECK(crc32(s + 4, 5, crc32(s, 4)) == 0xCBF43926, "crc32 in parts");
}

static void happyPath() {
  SimFlash f;
  Updater u(f);
  auto img = makeImage(82092, "2.2.0");     // like the real image: not a multiple of 64 or 4
  std::string r = cmd(u, "info", false);
  CHECK(starts(r, "ok fw info update 1 board " LUMARO_TX_BOARD) && has(r, "state idle: ok") &&
            has(r, "settings 0001/0000") && has(r, "bl F4000") && r.size() < 200, "info: %s", r.c_str());
  r = sendAll(u, img, "2.2.0");
  CHECK(has(r, "next 140AC"), "all data: %s", r.c_str());
  CHECK(u.active(), "update open");
  CHECK(starts(cmd(u, "info", false), "ok fw info") && has(cmd(u, "info", false), "receiving 2.2.0 82092/82092"),
        "info while receiving");
  r = cmd(u, "end");
  CHECK(starts(r, "ok fw verified version 2.2.0 size 82092"), "end: %s", r.c_str());
  CHECK(!memcmp(&f.mem[STAGE_START], img.data(), img.size()), "staged image = image");
  CHECK(f.badWrites == 0, "no write over programmed bits");
  r = cmd(u, "install");
  CHECK(starts(r, "ok fw install version 2.2.0") && lastAction == Action::INSTALL, "install: %s", r.c_str());
  SimOps o{f, 1L << 40};
  copyImage(o, APP_START, STAGE_START, (uint32_t)img.size());
  CHECK(appIs(f, img), "copied");
  CHECK(f.badWrites == 0, "copy: every page erased before writing");
  CHECK(f.word(STAGE_START + 0x14000) != 0xFFFFFFFF, "stage untouched by the copy");
}

static void chunkErrors() {
  SimFlash f;
  Updater u(f);
  auto img = makeImage(4096 + 100, "2.2.0");
  std::string r;
  CHECK(starts(cmd(u, dataLine(img, 0)), "err fw data 0: no update open"), "data before begin");
  CHECK(starts(cmd(u, "end"), "err fw end: no update open"), "end before begin");
  CHECK(starts(cmd(u, "install"), "err fw install: no verified image"), "install before begin");
  CHECK(starts(cmd(u, beginLine(img, "2.2.0"), false), "err fw begin: needs the *XX checksum"), "checksum needed");
  CHECK(!u.active(), "not opened without checksum");
  CHECK(starts(cmd(u, beginLine(img, "2.2.0")), "ok fw begin size 4196"), "begin");
  CHECK(starts(cmd(u, dataLine(img, 0)), "ok fw data 0 next 40"), "chunk 0");
  CHECK(starts(cmd(u, dataLine(img, 0)), "ok fw data 0 next 40"), "same chunk again (lost answer): answered again");
  CHECK(starts(cmd(u, dataLine(img, 0x80)), "err fw data 80: expected offset 40"), "skipped chunk");
  std::string bad = dataLine(img, 0x40);
  bad[12] = bad[12] == '0' ? '1' : '0';                      // one hex digit changed, CRC16 kept
  CHECK(starts(cmd(u, bad), "err fw data 40: CRC16 wrong"), "corrupt chunk: %s", cmd(u, bad).c_str());
  CHECK(starts(cmd(u, "data 40 0g " + std::string("0000")), "err fw data OFFSET"), "not hex");
  CHECK(starts(cmd(u, "data 40 abc 0000"), "err fw data OFFSET"), "odd number of digits");
  CHECK(starts(cmd(u, "data 40 " + std::string(130, 'a') + " 0000"), "err fw data OFFSET"), "too many bytes");
  CHECK(starts(cmd(u, "data 40"), "err fw data OFFSET"), "missing arguments");
  CHECK(starts(cmd(u, dataLine(img, 0x40) + " 1"), "err fw data: too many"), "extra argument");
  // a shorter chunk than expected (not the last)
  std::string shortc = "data 40 " + hex(&img[0x40], 8);
  char c[8];
  snprintf(c, sizeof c, " %04x", crc16(&img[0x40], 8));
  CHECK(starts(cmd(u, shortc + c), "err fw data 40: expected offset 40 with 64 bytes"), "short chunk");
  CHECK(starts(cmd(u, "end"), "err fw end: 64 of 4196 bytes"), "end too early");
  for (uint32_t off = 0x40; off < img.size(); off += CHUNK) r = cmd(u, dataLine(img, off));
  CHECK(has(r, "next 1064"), "rest: %s", r.c_str());
  CHECK(starts(cmd(u, "end"), "ok fw verified"), "then it verifies");
  CHECK(starts(cmd(u, "end"), "err fw end: no update open"), "end twice");
  CHECK(starts(cmd(u, "abort", false), "ok fw abort") && !u.active(), "abort without checksum");
  CHECK(starts(cmd(u, "install"), "err fw install: no verified image"), "nothing to install after abort");
  CHECK(starts(cmd(u, "frobnicate"), "err fw info | begin"), "unknown subcommand");
  CHECK(starts(cmd(u, "end now"), "err fw end: no arguments"), "end with argument");
}

static void beginErrors() {
  SimFlash f;
  Updater u(f);
  CHECK(starts(cmd(u, "begin 1023 00000000 2.2.0"), "err fw begin SIZE"), "too small");
  CHECK(starts(cmd(u, "begin 368641 00000000 2.2.0"), "err fw begin SIZE"), "too large");
  CHECK(starts(cmd(u, "begin 368640 00000000 2.2.0"), "ok fw begin size 368640"), "largest");
  CHECK(starts(cmd(u, "begin 5000 0000000 2.2.0"), "err fw begin SIZE"), "crc 7 digits");
  CHECK(starts(cmd(u, "begin 5000 00000000 2.2.0/x"), "err fw begin SIZE"), "bad version character");
  CHECK(starts(cmd(u, "begin 5000 00000000 1234567890123456"), "err fw begin SIZE"), "version too long");
  CHECK(starts(cmd(u, "begin 0x1388 00000000 2.2.0"), "err fw begin SIZE"), "size not decimal");
  CHECK(!u.active(), "a failed begin closes the update");
  // erasing: dirty pages erased, empty ones skipped
  memset(&f.mem[STAGE_START + PAGE], 0x00, 16);
  f.erases = 0;
  CHECK(has(cmd(u, "begin 9000 00000000 2.2.0"), "pages 3 erased 1"), "only the dirty page erased");
  f.failErase = true;
  memset(&f.mem[STAGE_START], 0x00, 16);
  CHECK(starts(cmd(u, "begin 9000 00000000 2.2.0"), "err fw begin: erasing 80000 failed"), "erase failure");
}

static void verifyErrors() {
  struct Case { const char *what; std::vector<uint8_t> img; const char *beginVersion; const char *err; } cases[] = {
      {"other board", makeImage(5000, "2.2.0", 0, "feather-nrf52840"), "2.2.0", "built for another board"},
      {"version differs", makeImage(5000, "2.2.0"), "2.3.0", "version in the image differs"},
      {"higher cap", makeImage(5000, "2.2.0", txlimit::TX_POWER_CAP_DBM + 2), "2.2.0", "higher TX power cap"},
  };
  for (auto &c : cases) {
    SimFlash f;
    Updater u(f);
    sendAll(u, c.img, c.beginVersion);
    std::string r = cmd(u, "end");
    CHECK(starts(r, "err fw end: ") && has(r, c.err) && !u.active(), "%s: %s", c.what, r.c_str());
  }
  {
    SimFlash f;
    Updater u(f);
    auto img = makeImage(5000, "2.2.0", -8);
    sendAll(u, img, "2.2.0");
    CHECK(starts(cmd(u, "end"), "ok fw verified"), "a lower power cap is fine");
  }
  {
    SimFlash f;
    Updater u(f);
    auto img = makeImage(5000, "2.2.0");
    memset(&img[0x400], 0, sizeof(ImageInfo));             // no descriptor (e.g. firmware 2.0.0)
    sendAll(u, img, "2.2.0");
    CHECK(has(cmd(u, "end"), "no image descriptor"), "no descriptor");
  }
  {
    SimFlash f;
    Updater u(f);
    auto img = makeImage(5000, "2.2.0");
    uint32_t sp = 0x10000000;
    memcpy(&img[0], &sp, 4);
    sendAll(u, img, "2.2.0");
    CHECK(has(cmd(u, "end"), "initial stack pointer not in RAM"), "bad stack pointer");
  }
  {
    SimFlash f;
    Updater u(f);
    auto img = makeImage(5000, "2.2.0");
    uint32_t reset = APP_START + 6000;                       // even and outside
    memcpy(&img[4], &reset, 4);
    sendAll(u, img, "2.2.0");
    CHECK(has(cmd(u, "end"), "reset handler outside"), "bad reset vector");
  }
  {
    SimFlash f;
    Updater u(f);
    auto img = makeImage(5000, "2.2.0");
    char b[80];
    snprintf(b, sizeof b, "begin 5000 %08x 2.2.0", crc32(img.data(), img.size()) ^ 1);
    cmd(u, b);
    for (uint32_t off = 0; off < img.size(); off += CHUNK) cmd(u, dataLine(img, off));
    CHECK(has(cmd(u, "end"), "CRC-32 of the image does not match"), "crc32 mismatch");
  }
}

static void blockedTests() {
  auto img = makeImage(5000, "2.2.0");
  struct Case { const char *what; void (*set)(SimFlash &); const char *err; } cases[] = {
      {"crc on", [](SimFlash &f) { f.setSettings(1, 0x1234); }, "CRC check on"},
      {"no valid app", [](SimFlash &f) { f.setSettings(0, 0); }, "no valid-app flag"},
      {"softdevice", [](SimFlash &f) { f.sdOn = true; }, "SoftDevice enabled"},
      {"uicr", [](SimFlash &f) { f.uicrBootloader = 0xFFFFFFFF; }, "bootloader address"},
      {"big app", [](SimFlash &f) { f.end = STAGE_START + 4; }, "overlaps the staging area"},
  };
  for (auto &c : cases) {
    SimFlash f;
    Updater u(f);
    c.set(f);
    std::string r = cmd(u, beginLine(img, "2.2.0"));
    CHECK(starts(r, "err fw begin: ") && has(r, c.err), "begin, %s: %s", c.what, r.c_str());
    std::string in = cmd(u, "info", false);
    CHECK(has(in, "blocked, ") && in.size() < 200, "info shows it (%s): %zu chars", c.what, in.size());
    // the same condition appearing after "fw end": install refused
    SimFlash g;
    Updater v(g);
    sendAll(v, img, "2.2.0");
    CHECK(starts(cmd(v, "end"), "ok fw verified"), "verified");
    c.set(g);
    r = cmd(v, "install");
    CHECK(starts(r, "err fw install: ") && has(r, c.err) && lastAction == Action::NONE && !v.active(),
          "install, %s: %s", c.what, r.c_str());
  }
  // the staged image changed between end and install (it is checked again)
  SimFlash f;
  Updater u(f);
  sendAll(u, img, "2.2.0");
  cmd(u, "end");
  f.mem[STAGE_START + 100] ^= 0xFF;
  CHECK(has(cmd(u, "install"), "CRC-32 of the image does not match") && lastAction == Action::NONE,
        "stage changed before install");
}

static void timeoutTest() {
  SimFlash f;
  Updater u(f);
  auto img = makeImage(5000, "2.2.0");
  cmd(u, beginLine(img, "2.2.0"));
  char r[100];
  CHECK(!u.tick(now + TIMEOUT_MS - 20, r, sizeof r) && u.active(), "not yet");
  CHECK(u.tick(now + TIMEOUT_MS, r, sizeof r) && !u.active() && starts(r, "err fw: no update command for 30 s"),
        "timeout: %s", r);
  CHECK(!u.tick(now + 2 * TIMEOUT_MS, r, sizeof r), "only once");
  CHECK(!u.tick(0xFFFFFFF0u, r, sizeof r), "idle never times out");
}

// power cut after every flash operation of the copy
static void powerCutTest() {
  auto oldImg = makeImage(3 * PAGE + 200, "2.1.0", 0, LUMARO_TX_BOARD, 7);
  auto newImg = makeImage(2 * PAGE + 900, "2.2.0", 0, LUMARO_TX_BOARD, 9);
  long total = 0;
  {
    SimFlash f;
    SimOps o{f, 1L << 40};
    copyImage(o, APP_START, STAGE_START, (uint32_t)newImg.size());
    total = (1L << 40) - o.budget;
  }
  int dfu = 0, complete = 0, hazard = 0, old = 0;
  for (long cut = 0; cut <= total; cut++) {
    SimFlash f;
    memcpy(&f.mem[APP_START], oldImg.data(), oldImg.size());
    memcpy(&f.mem[STAGE_START], newImg.data(), newImg.size());
    SimOps o{f, cut};
    copyImage(o, APP_START, STAGE_START, (uint32_t)newImg.size());
    bool empty = f.word(APP_START) == 0xFFFFFFFF && f.word(APP_START + 4) == 0xFFFFFFFF;
    if (empty) dfu++;                                        // bootloader stays in its USB mode
    else if (!memcmp(&f.mem[APP_START], oldImg.data(), oldImg.size())) old++;   // nothing done yet
    else if (!memcmp(&f.mem[APP_START], newImg.data(), newImg.size())) complete++;
    else hazard++;                                           // only between the last two word writes
    CHECK(f.badWrites == 0, "cut %ld: write without erase", cut);
  }
  CHECK(old == 1 && complete == 1 && hazard == 1 && dfu == total - 2,
        "power cut: %d of %ld cuts leave no application, %d old, %d complete, %d in the last-word window", dfu,
        total, old, complete, hazard);
  printf("power cut after each of %ld flash operations: old firmware %d, no app (bootloader, USB recovery) %d, "
         "new firmware %d, in the ~41 us window between the last two words %d\n", total, old, dfu, complete, hazard);
}

int main() {
  crcTests();
  happyPath();
  chunkErrors();
  beginErrors();
  verifyErrors();
  blockedTests();
  timeoutTest();
  powerCutTest();
  fprintf(stderr, "firmware update tests: %s\n", fails ? "FAIL" : "ok");
  return fails ? 1 : 0;
}
