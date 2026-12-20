// PC stand-ins for radio.cpp and board.cpp (test/cmd_test.cpp and the fuzzers). The radio stub
// checks what main.cpp asks for and aborts on anything outside the limits.
#include <stdio.h>
#include <stdlib.h>
#include "../../src/board.h"
#include "../../src/radio.h"
#include "../../src/txlimit.h"
#include "../../src/txplan.h"
#include "Arduino.h"
#include "flash_sim.h"

GPIO_T g_p0;
uint32_t g_ms;
SerialT Serial, Serial1;

namespace stub {
int bursts = 0;                    // radio::burst calls
uint64_t airUs = 0;                // sum of burst durations
bool sdOk = true, faultNext = false;
SimFlash flash;                    // board::flash()
uint32_t installSize = 0;          // board::install was called with this size (0: not called)
}

namespace board {
void wdtStart() {}
void wdtFeed() {}
bool wdtRunning() { return true; }
fwupdate::Flash &flash() { return stub::flash; }
void install(uint32_t size) {      // on the chip: copy from RAM and restart; here: the same copy, then return
  stub::installSize = size;
  SimOps o{stub::flash, 1L << 40};
  fwupdate::copyImage(o, fwupdate::APP_START, fwupdate::STAGE_START, size);
}
SdInfo softdeviceCheck() {
  SdInfo s = {};
  s.ok = stub::sdOk;
  s.appStart = s.size = 0x26000;
  snprintf(s.msg, sizeof s.msg, stub::sdOk ? "SoftDevice ok (stub)" : "MISMATCH (stub)");
  return s;
}
}  // namespace board

namespace radio {
static int8_t cur = 0;
bool validPower(int d) { return txlimit::validPower(d); }
bool init(int8_t d) { setPower(d); return true; }
void setPower(int8_t d) {
  if (!txlimit::validPower(d)) { fprintf(stderr, "BAD POWER %d\n", d); abort(); }
  cur = d;
}
int8_t power() { return cur; }
uint32_t faultCount() { return 0; }
BurstStats burst(const Slot *s, int n, int chipBytes, uint32_t us) {
  if (n <= 0 || n > 8) abort();
  if (chipBytes > lumaro::MAX_CHIP_BYTES) { fprintf(stderr, "chip overflow\n"); abort(); }
  for (int i = 0; i < n; i++)
    if (!txplan::txFreqOk(s[i].mhz)) { fprintf(stderr, "BAD TX FREQ %u\n", s[i].mhz); abort(); }
  if (us > txlimit::AIR_CMD_MAX_MS * 1000u) { fprintf(stderr, "LONG BURST %u us\n", us); abort(); }
  if (!stub::sdOk) { fprintf(stderr, "SENT WITH SOFTDEVICE MISMATCH\n"); abort(); }
  stub::bursts++;
  stub::airUs += us;
  g_ms += us / 1000;
  BurstStats b = {};
  b.frames = n;
  b.rounds = 1;
  b.us = us;
  if (stub::faultNext) { b.fault = true; stub::faultNext = false; }
  return b;
}
void rxConfigure(const RxConfig &) {}
void rxStart(uint16_t m) { if (m < 2400 || m > 2483) abort(); }
void rxStop() {}
bool rxActive() { return false; }
uint16_t rxFreq() { return 0; }
bool rxPoll(uint8_t *, int &) { return false; }
bool rssiPass(RssiStat *, int, uint32_t, int) { return true; }
int burstLog(uint16_t m, uint32_t, int, Burst *, int, uint32_t &s) {
  if (m < 2400 || m > 2483) abort();
  s = 0;
  return 0;
}
BleStats bleTest(uint8_t, uint32_t) { BleStats s = {}; return s; }
}  // namespace radio
