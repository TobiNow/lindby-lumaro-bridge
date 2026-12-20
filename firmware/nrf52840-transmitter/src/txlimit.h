// Transmit limits and the line protocol helpers (no hardware dependencies, tested on a PC in
// test/host_test.cpp and test/cmd_test.cpp):
//  - the TX power cap (compile time)
//  - the air time of one command and its hard cap
//  - a sliding-window air-time budget (rejects commands with "err busy")
//  - the optional line checksum "*XX" and strict number parsing
#pragma once
#include <stdint.h>

namespace txlimit {

// ---- firmware and UART protocol version ("ver" command; the ESP32 checks the protocol) ----------
#define LUMARO_TX_FW_VERSION "2.0.0"
constexpr int PROTO_VERSION = 2;

// ---- power cap ---------------------------------------------------------------------------------
// Highest TX power the firmware accepts, in dBm, over USB and the UART alike. Change it at build
// time only, e.g. in platformio.ini:  build_flags = -DLUMARO_TX_POWER_CAP_DBM=4
// It must be one of the chip's steps (8 7 6 5 4 3 2 0 -4 ...). You are responsible for staying
// within your local radio limits (Germany / EU: 10 mW EIRP including the antenna gain).
#ifndef LUMARO_TX_POWER_CAP_DBM
#define LUMARO_TX_POWER_CAP_DBM 0
#endif
constexpr int TX_POWER_CAP_DBM = LUMARO_TX_POWER_CAP_DBM;
constexpr int TX_POWER_DEFAULT_DBM = 0 < TX_POWER_CAP_DBM ? 0 : TX_POWER_CAP_DBM;

constexpr bool chipPowerStep(int dbm) {
  return dbm == 8 || dbm == 7 || dbm == 6 || dbm == 5 || dbm == 4 || dbm == 3 || dbm == 2 || dbm == 0 ||
         dbm == -4 || dbm == -8 || dbm == -12 || dbm == -16 || dbm == -20 || dbm == -40;
}
static_assert(chipPowerStep(TX_POWER_CAP_DBM), "LUMARO_TX_POWER_CAP_DBM must be one of 8 7 6 5 4 3 2 0 -4 -8 -12 -16 -20 -40");
static_assert(chipPowerStep(TX_POWER_DEFAULT_DBM), "default power");

// a chip step and not above the cap
constexpr bool validPower(int dbm) { return chipPowerStep(dbm) && dbm <= TX_POWER_CAP_DBM; }
// anything not allowed becomes the cap (last line of defence in radio::setPower)
constexpr int clampPower(int dbm) { return validPower(dbm) ? dbm : TX_POWER_CAP_DBM; }
// "0 -4 -8 ..." (the allowed values, for error messages)
void powerList(char *buf, int len);

// ---- air time per command ----------------------------------------------------------------------
// Longest legitimate command: a hold of 10 000 ms (the "hold" maximum) + the 600 ms B part =
// 10 600 ms, plus at most one unfinished round (< 15 ms) per part. The cap is just above that.
constexpr uint32_t AIR_CMD_MAX_MS = 11000;
constexpr uint32_t ROUND_ALLOWANCE_MS = 15;       // a part always finishes its round (8 slots < 15 ms)

// planned air time: a tap = A part + B part, a hold = holdMs (in up to 3 stages) + B part
uint32_t plannedAirMs(uint32_t aMs, uint32_t bMs, uint32_t holdMs);

// ---- air-time budget ---------------------------------------------------------------------------
// Sliding window over AIR_WINDOW_MS in AIR_BUCKETS buckets: a command is accepted only if the air
// time already used in the window plus its planned air time stays within AIR_BUDGET_MS.
// Longest legitimate run: the planner bringing all 4 lamps from one end of both scales to the
// other = 4 x 17 taps x ~0.75 s = ~51 s on air; continuous use paced by the ESP32 (one tap per
// 0.9 s) = 82 % duty. 300 s per 600 s lets that run several times over and stops endless sending.
constexpr uint32_t AIR_WINDOW_MS = 600000;
constexpr uint32_t AIR_BUDGET_MS = 300000;
constexpr int AIR_BUCKETS = 60;
constexpr uint32_t AIR_BUCKET_MS = AIR_WINDOW_MS / AIR_BUCKETS;
static_assert(AIR_BUDGET_MS >= AIR_CMD_MAX_MS, "the budget must fit the longest command");

class AirBudget {
 public:
  // true if a command of plannedMs may start at `now` (ms); else retryMs = how long until it fits
  bool allow(uint32_t now, uint32_t plannedMs, uint32_t &retryMs);
  void spend(uint32_t now, uint32_t ms);       // record air time actually sent
  uint32_t used(uint32_t now);                 // air time in the window ending at `now`
  void reset();

 private:
  void advance(uint32_t now);
  uint32_t ms_[AIR_BUCKETS] = {0};
  uint32_t epoch_[AIR_BUCKETS] = {0};          // bucket number (now / AIR_BUCKET_MS) of each entry
  bool any_ = false;
};

// ---- line checksum -----------------------------------------------------------------------------
// A line may end in "*XX": XX = XOR of all bytes before the '*', two hex digits (NMEA style).
// The ESP32 always adds it. Returns 1 = checksum present and right (removed from the line),
// 0 = no checksum, -1 = malformed or wrong.
int stripChecksum(char *line);
uint8_t checksum(const char *s, int n);

// ---- strict numbers ----------------------------------------------------------------------------
// Only digits of the base (hex: 0-9 a-f A-F; decimal: an optional leading '-' and 0-9), no "0x",
// '+', spaces or other characters; at most 9 characters.
bool parseNum(const char *s, int base, long lo, long hi, long &v);

}  // namespace txlimit
