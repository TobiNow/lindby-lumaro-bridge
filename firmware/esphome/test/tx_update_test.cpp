// PC test of tx_update.h (the ESP32 side of the transmitter update) against the transmitter's own
// update code (firmware/nrf52840-transmitter/src/fwupdate.cpp) on a simulated flash, over a simulated
// 115200 baud line: automatic decisions, the manual reinstall, the real built-in image, damaged / lost /
// late lines, blocked transmitters, a transmitter that dies or reports another version after the install.
#include <stdio.h>
#include <string.h>

#include <deque>
#include <string>
#include <vector>

#include "../tx_update.h"
#include "fwupdate.h"
#include "txlimit.h"
#include "stub/flash_sim.h"

static int bad = 0;
#define CHECK(c, ...)                                         \
  do {                                                        \
    if (!(c)) {                                               \
      printf("FAIL line %d: %s: ", __LINE__, #c);             \
      printf(__VA_ARGS__);                                    \
      printf("\n");                                           \
      bad++;                                                  \
    }                                                         \
  } while (0)

static bool has(const std::string &s, const char *p) { return s.find(p) != std::string::npos; }

// ---- images as the transmitter build makes them (vector table, descriptor inside)
static std::vector<uint8_t> makeImage(uint32_t size, const char *version, int cap = 0, uint32_t seed = 7) {
  std::vector<uint8_t> img(size);
  for (uint32_t i = 0; i < size; i++) {
    seed = seed * 1103515245 + 12345;
    img[i] = (uint8_t)(seed >> 16);
  }
  uint32_t sp = fwupdate::RAM_END, reset = fwupdate::APP_START + 0x201;
  memcpy(&img[0], &sp, 4);
  memcpy(&img[4], &reset, 4);
  fwupdate::ImageInfo in = fwupdate::IMAGE_INFO;
  memset(in.version, 0, sizeof in.version);
  strncpy(in.version, version, sizeof in.version - 1);
  in.powerCapDbm = cap;
  memcpy(&img[0x400], &in, sizeof in);
  return img;
}
struct OwnedImage {
  std::vector<uint8_t> bytes;
  std::string version;
  txupd::Image img;
  OwnedImage(std::vector<uint8_t> b, const char *v, int cap = 0, int proto = 2) : bytes(std::move(b)), version(v) {
    img = {bytes.data(), (uint32_t) bytes.size(), txupd::crc32(bytes.data(), (uint32_t) bytes.size()),
           version.c_str(), LUMARO_TX_BOARD, cap, proto, 1};
  }
};

// ---- the transmitter: main.cpp's line handling around the real fwupdate::Updater
struct SimNrf {
  SimFlash flash;
  fwupdate::Updater fw{flash};
  std::string version = "2.1.0";
  int cap = 0, proto = 2, fwupd = 1;
  bool running = true, dieAfterInstall = false;
  std::string versionAfterInstall;            // "" = what the installed image says
  uint32_t restartAt = 0, busyUntil = 0;
  // faults
  int corruptEvery = 0, dropEvery = 0, lateEvery = 0, bannerAtLine = 0, nIn = 0, nOut = 0;
  uint32_t lateMs = 2600;
  std::vector<std::pair<uint32_t, std::string>> out;   // (time at the ESP32, line)
  uint32_t wireFree = 0;
  int maxLineIn = 0;

  void reply(const std::string &l, uint32_t now, uint32_t extra = 0) {
    nOut++;
    if (dropEvery && nOut % dropEvery == 0) return;
    if (lateEvery && nOut % lateEvery == 0) extra += lateMs;
    uint32_t t = (now > wireFree ? now : wireFree) + extra + (uint32_t)(l.size() + 1) * 87 / 1000 + 1;
    if (!extra) wireFree = t;
    out.push_back({t, l});
  }
  std::deque<std::pair<uint32_t, std::string>> in;      // (arrival time, line)
  void line(const std::string &l, uint32_t at) { in.push_back({at, l}); }
  void process(std::string l, uint32_t now) {
    nIn++;
    if ((int) l.size() > maxLineIn) maxLineIn = (int) l.size();
    if (corruptEvery && nIn % corruptEvery == 0 && l.size() > 12) l[10] = l[10] == 'a' ? 'b' : 'a';
    if (!running || (int32_t)(now - busyUntil) < 0) return;            // restarting: the line is lost
    if (bannerAtLine && nIn == bannerAtLine) {                          // a reset in the middle
      char ab[] = "abort", rr[200];
      fw.command(ab, false, now, rr, sizeof rr);
      reply("# LUMARO TX nRF52840 fw " + version + " proto 2 - sends only on command. Type help.", now);
      return;
    }
    if (l.size() > 159) { reply("err line too long (max 159 characters), ignored", now); return; }
    char b[160];
    strcpy(b, l.c_str());
    int cs = txlimit::stripChecksum(b);
    if (cs < 0) { reply("err checksum: wrong or malformed *XX, line ignored", now); return; }
    for (char *p = b; *p; p++) *p = (char) tolower(*p);
    if (!strcmp(b, "ver")) {
      char v[200];
      snprintf(v, sizeof v, "ok ver fw %s proto %d power-cap %d dBm air-cap 11000 ms budget 300000 ms per 600 s "
               "softdevice ok%s", version.c_str(), proto, cap, fwupd ? " fwupdate 1" : "");
      reply(v, now);
      return;
    }
    if (strncmp(b, "fw", 2) || !(b[2] == 0 || b[2] == ' ')) { reply("ok status", now); return; }
    if (!fwupd) { reply("err unknown command 'fw' (help)", now); return; }
    char r[200];
    int erases = flash.erases;
    fwupdate::Action a = fw.command(b + 2, cs > 0, now, r, sizeof r);
    uint32_t took = (uint32_t)(flash.erases - erases) * 85;            // the CPU stalls while erasing
    reply(r, now, took);
    if (a == fwupdate::Action::INSTALL) {
      SimOps o{flash, 1L << 40};
      fwupdate::copyImage(o, fwupdate::APP_START, fwupdate::STAGE_START, fw.size());
      const fwupdate::ImageInfo *in = fwupdate::findInfo(&flash.mem[fwupdate::APP_START], fw.size());
      version = !versionAfterInstall.empty() ? versionAfterInstall : in ? in->version : "?";
      uint32_t pages = (fw.size() + 4095) / 4096;
      busyUntil = now + pages * 85 + 100;
      restartAt = busyUntil + 3000;                                     // it waits 3 s for USB at start
      running = false;
      char ab[] = "abort", rr[200];                                      // a fresh start: nothing open
      fw.command(ab, false, now, rr, sizeof rr);
    }
  }
  void tick(uint32_t now) {
    while (!in.empty() && (int32_t)(now - in.front().first) >= 0) {
      std::string l = in.front().second;
      in.pop_front();
      process(l, now);
    }
    if (!running && restartAt && (int32_t)(now - restartAt) >= 0) {
      restartAt = 0;
      if (dieAfterInstall) return;
      running = true;
      reply("# LUMARO TX nRF52840 fw " + version + " proto 2 - sends only on command. Type help.", now);
      reply("ok status power 0 dBm", now);
    }
    char r[100];
    if (running && fw.tick(now, r, sizeof r)) reply(r, now);
  }
  bool installed(const std::vector<uint8_t> &img) {
    return !memcmp(&flash.mem[fwupdate::APP_START], img.data(), img.size());
  }
};

// ---- the ESP32: handle_line's order (update lines first, then "ok ver"), the 2 ms pump
struct Run {
  std::vector<txupd::Updater::Msg> msgs;
  std::string status;
  int linesOut = 0, maxLine = 0, verSent = 0;
  uint32_t t = 0;
  bool queueIdle = true;
};
static void esp_line(txupd::Updater &u, const std::string &l, uint32_t now) {
  if (u.on_line(l, now)) return;
  txupd::Ver v;
  if (txupd::parse_ver(l, v)) u.on_ver(v, now);
}
static void pump(txupd::Updater &u, SimNrf &n, Run &r) {
  for (const auto &m : u.take_msgs()) {
    r.msgs.push_back(m);
    if (m.status) r.status = m.text;
  }
  std::string o = u.take_output();
  size_t p = 0;
  uint32_t at = r.t;
  while (p < o.size()) {
    size_t e = o.find('\n', p);
    std::string l = o.substr(p, e - p);
    p = e + 1;
    r.linesOut++;
    if ((int) l.size() > r.maxLine) r.maxLine = (int) l.size();
    if (l == "ver") r.verSent++;
    at += (uint32_t)(l.size() + 1) * 87 / 1000 + 1;
    n.line(l, at);
  }
}
// runs until `until` ms or (stopWhenIdle) the update is over
static void run(txupd::Updater &u, SimNrf &n, Run &r, uint32_t until, bool stopWhenIdle = true) {
  for (; r.t < until; r.t++) {
    n.tick(r.t);
    for (size_t i = 0; i < n.out.size();) {
      if ((int32_t)(r.t - n.out[i].first) >= 0) {
        std::string l = n.out[i].second;
        n.out.erase(n.out.begin() + i);
        esp_line(u, l, r.t);
        pump(u, n, r);
      } else {
        i++;
      }
    }
    if (r.t % 2 == 0) {
      u.tick(r.t, r.queueIdle);
      pump(u, n, r);
    }
    if (stopWhenIdle && !u.active() && n.out.empty() && r.t > 50) break;
  }
}
static void boot(txupd::Updater &u, SimNrf &n, Run &r) {     // the ESP32 asks "ver" 3 s after its start
  r.t += 3000;
  n.line("ver", r.t);
  run(u, n, r, r.t + 200, false);
}
static bool msg_has(const Run &r, const char *p) {
  for (const auto &m : r.msgs)
    if (has(m.text, p)) return true;
  return false;
}

static void versions() {
  bool ok;
  CHECK(txupd::compare_versions("2.1.0", "2.0.0", ok) == 1 && ok, "newer");
  CHECK(txupd::compare_versions("2.10.0", "2.9.9", ok) == 1 && ok, "numeric, not text");
  CHECK(txupd::compare_versions("2.1", "2.1.0", ok) == 0 && ok, "missing parts are 0");
  CHECK(txupd::compare_versions("2.1.0-rc1", "2.1.0", ok) == -1 && ok, "pre-release is older");
  CHECK(txupd::compare_versions("2.1.0-rc2", "2.1.0-rc1", ok) == 1 && ok, "pre-releases");
  CHECK(txupd::compare_versions("2.1.0+abc", "2.1.0", ok) == 0 && ok, "build metadata ignored");
  CHECK(txupd::compare_versions("3", "2.99.99", ok) == 1 && ok, "major only");
  const char *badv[] = {"", "x", "2.", "2..1", ".1", "2.1.0-", "2.1.0 ", "v2.1.0", "1234567.0", "2.1.0.1", "2.1x"};
  for (const char *b : badv) {
    txupd::compare_versions(b, "2.1.0", ok);
    CHECK(!ok, "'%s' must not parse", b);
  }
  txupd::Ver v;
  CHECK(txupd::parse_ver("ok ver fw 2.1.0 proto 2 power-cap 0 dBm air-cap 11000 ms budget 300000 ms per 600 s "
                         "softdevice ok fwupdate 1", v) &&
            v.fw == "2.1.0" && v.proto == 2 && v.has_cap && v.power_cap == 0 && v.fwupdate == 1,
        "2.1.0 ver line");
  CHECK(txupd::parse_ver("ok ver fw 2.0.0 proto 2 power-cap 0 dBm air-cap 11000 ms budget 300000 ms per 600 s "
                         "softdevice ok", v) && v.fw == "2.0.0" && v.fwupdate == 0,
        "2.0.0 ver line: no update over the UART");
  CHECK(!txupd::parse_ver("ok status", v), "not a ver line");
}

// the generated nrf_image.h is what the UF2 holds, and the transmitter would accept it
static void builtIn() {
  const auto &I = txupd::BUILT_IN;
  CHECK(txupd::crc32(I.data, I.size) == I.crc, "CRC-32 of the built-in image");
  const fwupdate::ImageInfo *in = fwupdate::findInfo(I.data, I.size);
  CHECK(in && !strcmp(in->version, I.version) && !strcmp(in->board, I.board) && in->powerCapDbm == I.power_cap &&
            (int) in->uartProto == I.uart_proto && (int) in->updateProto == I.update_proto,
        "descriptor of the built-in image = nrf_image.h constants");
  CHECK(I.uart_proto == lumaro::TX_PROTO, "built-in image speaks this ESP32's protocol");
}

// automatic: transmitter 2.1.0, built-in 2.2.0 -> installed, checked, done
static void autoUpdate() {
  OwnedImage im(makeImage(82092, "2.2.0"), "2.2.0");
  txupd::Updater u(im.img, 2);
  SimNrf n;
  Run r;
  boot(u, n, r);
  CHECK(u.active(), "started automatically: %s", r.status.c_str());
  run(u, n, r, 200000);
  CHECK(!u.active() && has(r.status, "transmitter updated to 2.2.0 (automatic, attempt 1/3)"), "status: %s",
        r.status.c_str());
  CHECK(n.installed(im.bytes) && n.version == "2.2.0", "image in the application area");
  CHECK(u.progress() == 100 && u.chunk_retries() == 0, "progress %d retries %u", u.progress(), u.chunk_retries());
  CHECK(r.maxLine <= 159 && n.maxLineIn <= 159, "lines fit the transmitter's buffer (%d)", r.maxLine);
  uint32_t took = r.t - 3000;
  CHECK(took < 60000, "took %u ms", took);
  printf("  automatic update of %u bytes: %d lines, %.1f s simulated (115200 baud)\n", im.img.size, r.linesOut,
         took / 1000.0);
  // the next start: same version -> nothing happens
  txupd::Updater u2(im.img, 2);
  Run r2;
  r2.t = r.t;
  boot(u2, n, r2);
  CHECK(!u2.active() && has(r2.status, "2.2.0 = built-in 2.2.0: up to date") && r2.linesOut == 0, "%s",
        r2.status.c_str());
}

// the real built-in image: "up to date" on a 2.1.0 transmitter; the manual reinstall goes through the
// transmitter's checks (vector table, descriptor, board, power cap) and back to 2.1.0
static void manualReinstallRealImage() {
  txupd::Updater u(txupd::BUILT_IN, 2);
  SimNrf n;
  n.version = txupd::BUILT_IN.version;
  Run r;
  boot(u, n, r);
  CHECK(!u.active() && has(r.status, "up to date") && r.linesOut == 0, "%s", r.status.c_str());
  CHECK(u.request_manual(r.t) && !u.request_manual(r.t), "manual start, not twice");
  CHECK(!u.blocks_sending(), "waiting for the queue does not block it");
  r.queueIdle = false;
  run(u, n, r, r.t + 1000, false);
  CHECK(u.state() == txupd::Updater::WAIT_QUEUE && r.linesOut == 0, "waits while the queue is busy");
  r.queueIdle = true;
  run(u, n, r, r.t + 10, false);
  CHECK(u.blocks_sending(), "lamp commands blocked during the update");
  run(u, n, r, 200000);
  CHECK(has(r.status, "transmitter updated to 2.1.0 (manual)") && n.installed(std::vector<uint8_t>(
            txupd::BUILT_IN.data, txupd::BUILT_IN.data + txupd::BUILT_IN.size)),
        "%s", r.status.c_str());
  CHECK(u.auto_attempts() == 0, "manual does not count as automatic");
}

static void decisions() {
  OwnedImage im(makeImage(5000, "2.1.0"), "2.1.0");
  {  // transmitter newer: kept
    txupd::Updater u(im.img, 2);
    SimNrf n;
    n.version = "2.2.0";
    Run r;
    boot(u, n, r);
    CHECK(!u.active() && has(r.status, "newer than the built-in 2.1.0: kept") && r.linesOut == 0, "%s",
          r.status.c_str());
    n.proto = 3;
    n.line("ver", r.t);
    run(u, n, r, r.t + 100, false);
    CHECK(has(r.status, "UART protocol 3") && has(r.status, "update the ESP32 firmware"), "%s", r.status.c_str());
  }
  {  // 2.0.0: no update over the UART
    OwnedImage im2(makeImage(5000, "2.1.0"), "2.1.0");
    txupd::Updater u(im2.img, 2);
    SimNrf n;
    n.version = "2.0.0";
    n.fwupd = 0;
    Run r;
    boot(u, n, r);
    CHECK(!u.active() && has(r.status, "cannot be updated over the UART") && r.linesOut == 0, "%s", r.status.c_str());
    CHECK(u.request_manual(r.t), "manual start");
    run(u, n, r, r.t + 10000);
    CHECK(has(r.status, "failed") && has(r.status, "over USB") && n.flash.erases == 0, "manual on 2.0.0: %s",
          r.status.c_str());
  }
  {  // unreadable version: nothing automatic
    txupd::Updater u(im.img, 2);
    SimNrf n;
    n.version = "dev";
    Run r;
    boot(u, n, r);
    CHECK(!u.active() && has(r.status, "not understood"), "%s", r.status.c_str());
  }
  {  // built-in image with a higher power cap: refused before anything is erased
    OwnedImage hot(makeImage(5000, "2.2.0", 4), "2.2.0", 4);
    txupd::Updater u(hot.img, 2);
    SimNrf n;
    Run r;
    boot(u, n, r);
    run(u, n, r, r.t + 10000);
    CHECK(has(r.status, "4 dBm") && n.flash.erases == 0 && n.version == "2.1.0", "%s", r.status.c_str());
  }
  {  // built-in image of another protocol (the build refuses it for nrf_image.h; checked here too)
    OwnedImage other(makeImage(5000, "2.2.0"), "2.2.0", 0, 3);
    txupd::Updater u(other.img, 2);
    SimNrf n;
    Run r;
    boot(u, n, r);
    run(u, n, r, r.t + 10000);
    CHECK(has(r.status, "UART protocol 3") && n.flash.erases == 0, "%s", r.status.c_str());
  }
}

// damaged, lost and late lines: the update still ends with exactly the image
static void badLine(int corrupt, int drop, int late, const char *what) {
  OwnedImage im(makeImage(30000, "2.2.0"), "2.2.0");
  txupd::Updater u(im.img, 2);
  SimNrf n;
  n.corruptEvery = corrupt;
  n.dropEvery = drop;
  n.lateEvery = late;
  Run r;
  boot(u, n, r);
  run(u, n, r, 400000);
  CHECK(has(r.status, "transmitter updated to 2.2.0") && n.installed(im.bytes), "%s: %s", what, r.status.c_str());
  CHECK(u.chunk_retries() > 0 && msg_has(r, "sending it again"), "%s: chunks sent again, logged", what);
  printf("  %s: %u chunks sent again, %.1f s\n", what, u.chunk_retries(), (r.t - 3000) / 1000.0);
}

static void failures() {
  OwnedImage im(makeImage(30000, "2.2.0"), "2.2.0");
  {  // bootloader CRC check on: blocked, 3 automatic attempts 30 s apart, then none
    txupd::Updater u(im.img, 2);
    SimNrf n;
    n.flash.setSettings(0x0001, 0x1234);
    Run r;
    boot(u, n, r);
    run(u, n, r, r.t + 5000);
    CHECK(has(r.status, "cannot install now: bootloader CRC check on") && has(r.status, "next attempt in 30 s"), "%s",
          r.status.c_str());
    run(u, n, r, r.t + 200000, false);
    CHECK(u.auto_attempts() == 3 && has(r.status, "no more automatic attempts") && n.flash.erases == 0, "%d: %s",
          u.auto_attempts(), r.status.c_str());
    int lines = r.linesOut;
    n.line("ver", r.t);                                     // e.g. the keep-alive's "ver"
    run(u, n, r, r.t + 60000, false);
    CHECK(r.linesOut == lines && !u.active(), "no fourth attempt");
    CHECK(u.request_manual(r.t), "manual still possible");
  }
  {  // the transmitter dies in the copy (power cut): recover over USB
    txupd::Updater u(im.img, 2);
    SimNrf n;
    n.dieAfterInstall = true;
    Run r;
    boot(u, n, r);
    run(u, n, r, 400000);
    CHECK(has(r.status, "does not answer after the install: recover it over USB"), "%s", r.status.c_str());
  }
  {  // another version after the install
    txupd::Updater u(im.img, 2);
    SimNrf n;
    n.versionAfterInstall = "2.1.0";
    Run r;
    boot(u, n, r);
    run(u, n, r, 400000);
    CHECK(has(r.status, "after the install the transmitter reports 2.1.0, expected 2.2.0"), "%s", r.status.c_str());
  }
  {  // a reset in the middle of the transfer: the old firmware keeps running, attempt 2 succeeds
    txupd::Updater u(im.img, 2);
    SimNrf n;
    n.bannerAtLine = 100;
    Run r;
    boot(u, n, r);
    run(u, n, r, 30000);
    CHECK(has(r.status, "restarted during the update") && n.version == "2.1.0", "%s", r.status.c_str());
    run(u, n, r, 400000, false);
    CHECK(has(r.status, "transmitter updated to 2.2.0 (automatic, attempt 2/3)") && n.installed(im.bytes), "%s",
          r.status.c_str());
  }
  {  // the transmitter does not answer at all
    txupd::Updater u(im.img, 2);
    SimNrf n;
    Run r;
    r.t = 3000;
    CHECK(u.request_manual(r.t), "manual");
    n.running = false;
    run(u, n, r, 20000);
    CHECK(has(r.status, "the transmitter does not answer") && !u.active(), "%s", r.status.c_str());
  }
  {  // the transmit queue never empties
    txupd::Updater u(im.img, 2);
    SimNrf n;
    Run r;
    r.queueIdle = false;
    boot(u, n, r);
    run(u, n, r, 200000);
    CHECK(has(r.status, "the transmit queue did not empty") && n.flash.erases == 0, "%s", r.status.c_str());
  }
  {  // the transmitter's own 30 s timeout (e.g. the ESP32 stopped sending): reported, retried later
    txupd::Updater u(im.img, 2);
    SimNrf n;
    Run r;
    boot(u, n, r);
    run(u, n, r, r.t + 2000, false);                        // in the middle of the data
    CHECK(u.state() == txupd::Updater::DATA, "sending");
    n.reply("err fw: no update command for 30 s, update aborted", r.t);
    run(u, n, r, r.t + 100, false);
    CHECK(has(r.status, "transmitter: no update command for 30 s"), "%s", r.status.c_str());
  }
}

int main() {
  versions();
  builtIn();
  autoUpdate();
  manualReinstallRealImage();
  decisions();
  badLine(37, 0, 0, "every 37th line damaged");
  badLine(0, 53, 0, "every 53rd answer lost");
  badLine(0, 0, 41, "every 41st answer 2.6 s late");
  badLine(29, 61, 43, "all three");
  failures();
  printf("tx_update.h test: %s\n", bad ? "FAIL" : "all OK");
  return bad ? 1 : 0;
}
