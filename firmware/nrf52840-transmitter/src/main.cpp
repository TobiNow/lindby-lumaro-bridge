// Lindby Lumaro transmitter - nRF52840 (Pro Micro nRF52840 / nice!nano compatible)
//
// Sends Lindby Lumaro remote frames like the original remote: each frame on all configured
// frequencies in turn, back to back, first ~140 ms of type A frames (byte 10 = code), then
// ~600 ms of type B frames (byte 10 = 00), same counter. Byte 11 depends on the frequency band,
// so one frame per band is built (K per list entry, see "freqs").
// The round takes longer than the remote's 8.16 ms: the nRF52840 needs a ramp-up (~40 us with
// fast ramp-up) per frequency change, the remote ~16 us. Expected, not a bug; "ok sent" reports
// the measured timing.
// Nothing is sent on its own: only on a command over USB serial or the UART.
//
// Line commands (115200 baud, end with Enter; numbers in hex unless noted), accepted on USB serial
// and on the hardware UART for the ESP32 (TX = P0.06, RX = P0.08); answers go to both:
//   on [G]  off [G]        ON (01) / OFF (09), group G (0-4, default: current group)
//   gon G   goff G         group button G ON / OFF (G1 0C/19, G2 05/14, G3 06/15, G4 07/08)
//   send B9 [G]            any code byte (e.g. 14 = G2 OFF, 85 = held G2 ON)
//   seq [N]                show / set the next counter value (hex)
//   group G                default group (0-4)
//   id XXXX [B12]          remote ID (MAC bytes 5-6) and byte 12, e.g. id 2EA5 F8
//   power DBM              TX power in dBm (decimal): 8 7 6 5 4 3 2 0 -4 -8 -12 -16 -20 -40
//   freqs [M[:K] ...]      show / set the frequency list (MHz decimal 2400-2483, max 8) with the
//                          checksum constant K (hex) per entry; without :K the band default
//                          (2404/2407 56, 2442/2445 7C, 2472/2475 9A, else 52 + MHz - 2400).
//                          "freqs default" = the measured 6. Setting the list uses all entries.
//   only M [M ...] | all   transmit on this subset of the list only (e.g. "only 2404")
//   pre N                  preamble length in symbols (decimal 1-24, remote: 8)
//   ams N  bms N           duration of the A / B part in ms (decimal)
//   dump [B9] [G]          print MAC and chip bytes per band (nothing is sent)
//   rx on|off              receiving (default on): every new frame heard -> one "rx ..." line
//   rxfreq M               receive frequency in MHz (decimal, default 2404)
//   rxstat                 receive counters (sync matches, valid frames)
//   survey [S] [M|A-B ...] receive survey for S seconds (decimal, default 30): hops over the
//                          frequencies (default 2401-2411 2439-2449 2469-2479), 100 ms each,
//                          counts valid frames, RSSI and K per frequency, then prints a table.
//   survey stop            end early (prints the table)
//   status  help
// Answers: "ok ..." or "err ...", one line each. Received frames come as
//   rx id 2EA5 seq 79 group 2 code 05 b10 05 b12 F8 rssi -61 k 56 mhz 2404
// (one line per new id/seq/code; repeats of the same tap are counted, not printed; the fields up
// to rssi keep their order because the ESPHome side parses them).
#include <Arduino.h>
#include <Adafruit_TinyUSB.h>   // USB serial (PlatformIO links it only when included)
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "lumaro_frame.h"
#include "radio.h"
#include "txplan.h"

using namespace lumaro;
using txplan::Chan;
using txplan::MAX_CHANS;

static const int LED_PIN_NRF = 15;           // P0.15, blue LED on nice!nano-style boards
static const int UART_TX_PIN = 11;           // Arduino pin 11 = P0.06 (Feather pin map)
static const int UART_RX_PIN = 12;           // Arduino pin 12 = P0.08

// every answer goes to USB and to the UART (the ESP32 reads the UART)
class DualOut : public Print {
 public:
  size_t write(uint8_t c) override {
    Serial.write(c);
    Serial1.write(c);
    return 1;
  }
  size_t write(const uint8_t *b, size_t n) override {
    Serial.write(b, n);
    Serial1.write(b, n);
    return n;
  }
};
static DualOut out;

struct Config {
  Remote remote = {{0x2E, 0xA5}, 0xF8};      // remote 1
  uint8_t seq = 0;
  uint8_t group = 2;
  uint16_t aMs = 140;
  uint16_t bMs = 600;
  int8_t power = 8;
  Chan chans[MAX_CHANS];
  uint8_t nChans = 0;
  uint8_t pre = PRE_SYMBOLS;
  bool rx = true;
  uint16_t rxFreq = 2404;
};
static Config cfg;

// RAM buffers (the radio reads them by DMA): one A and one B frame per band
static uint8_t bufA[MAX_CHANS][MAX_CHIP_BYTES];
static uint8_t bufB[MAX_CHANS][MAX_CHIP_BYTES];

struct RxStats {
  uint32_t syncs = 0;      // packets after a sync match (incl. noise)
  uint32_t valid = 0;      // PHR + CRC right
  uint32_t shown = 0;      // printed as new
};
static RxStats rxs;

// ---- survey (receive only): frames, RSSI and K per frequency ------------------------------------
static const int MAX_SURVEY = 84;             // 2400-2483
static const uint32_t SURVEY_DWELL_MS = 100;  // > 12 remote rounds of 8.16 ms
struct SurveyStat {
  uint16_t mhz;
  uint32_t syncs, frames;
  int32_t rssiSum;
  int16_t rssiMin, rssiMax;
  uint8_t k[3];
  uint16_t kn[3];
  uint16_t kOther;
};
struct Survey {
  bool on = false;
  int n = 0, idx = 0;
  uint32_t startMs = 0, endMs = 0, nextMs = 0;
  SurveyStat st[MAX_SURVEY];
};
static Survey sv;

static void led(bool on) {
  if (on) NRF_P0->OUTSET = 1u << LED_PIN_NRF;
  else NRF_P0->OUTCLR = 1u << LED_PIN_NRF;
}

static void printHex(const uint8_t *d, int n) {
  for (int i = 0; i < n; i++) out.printf("%02X", d[i]);
}

static void printStatus() {
  out.printf("ok status id %02X%02X b12 %02X seq %02X group %u power %d dBm A %u ms B %u ms pre %u freqs ",
             cfg.remote.id[0], cfg.remote.id[1], cfg.remote.b12, cfg.seq, cfg.group, cfg.power,
             cfg.aMs, cfg.bMs, cfg.pre);
  for (int i = 0; i < cfg.nChans; i++) {
    char b[12];
    txplan::formatChan(cfg.chans[i], b, sizeof b);
    out.printf("%s%s", i ? "," : "", b);
  }
  out.print(" use ");
  bool any = false;
  for (int i = 0; i < cfg.nChans; i++)
    if (cfg.chans[i].use) { out.printf("%s%u", any ? "," : "", cfg.chans[i].mhz); any = true; }
  if (!any) out.print("none");
  out.printf(" rx %s %u MHz%s\n", cfg.rx ? "on" : "off", cfg.rxFreq, sv.on ? " (survey running)" : "");
}

static void rxRestart() {
  if (cfg.rx) radio::rxStart(cfg.rxFreq);
  else radio::rxStop();
}

// ---- survey ------------------------------------------------------------------------------------
static void surveyFinish() {
  if (!sv.on) return;
  sv.on = false;
  uint32_t total = 0;
  int heard = 0;
  for (int i = 0; i < sv.n; i++) {
    SurveyStat &s = sv.st[i];
    total += s.frames;
    if (!s.frames && !s.syncs) continue;
    heard++;
    out.printf("survey %u MHz frames %lu syncs %lu", s.mhz, s.frames, s.syncs);
    if (s.frames) {
      out.printf(" rssi %d/%ld/%d k", s.rssiMin, s.rssiSum / (int32_t)s.frames, s.rssiMax);
      for (int j = 0; j < 3; j++)
        if (s.kn[j]) out.printf(" %02X:%u", s.k[j], s.kn[j]);
      if (s.kOther) out.printf(" other:%u", s.kOther);
    }
    out.println();
  }
  out.printf("ok survey done %lu s, %d frequencies, dwell %lu ms, %d with syncs, %lu frames "
             "(rssi min/avg/max dBm; k = checksum constant -> band)\n",
             (millis() - sv.startMs) / 1000, sv.n, SURVEY_DWELL_MS, heard, total);
  rxRestart();
}

static void surveyStep() {
  if (!sv.on) return;
  uint32_t now = millis();
  if ((int32_t)(now - sv.endMs) >= 0) { surveyFinish(); return; }
  if ((int32_t)(now - sv.nextMs) >= 0) {
    sv.idx = (sv.idx + 1) % sv.n;
    radio::rxStart(sv.st[sv.idx].mhz);
    sv.nextMs = now + SURVEY_DWELL_MS;
  }
}

static void surveyCount(bool valid, const uint8_t *mac, int rssi) {
  SurveyStat &s = sv.st[sv.idx];
  s.syncs++;
  if (!valid) return;
  s.frames++;
  s.rssiSum += rssi;
  if (rssi < s.rssiMin) s.rssiMin = rssi;
  if (rssi > s.rssiMax) s.rssiMax = rssi;
  uint8_t k = checksumK(mac);
  for (int j = 0; j < 3; j++) {
    if (s.kn[j] && s.k[j] == k) { s.kn[j]++; return; }
    if (!s.kn[j]) { s.k[j] = k; s.kn[j] = 1; return; }
  }
  s.kOther++;
}

// ---- receiving ---------------------------------------------------------------------------------
// one line per new (id, seq, group, b9, b10); frames of the same tap repeat for ~0.8 s
static void rxHandle() {
  static uint8_t buf[RX_BYTES];
  static uint8_t lastKey[6] = {0};          // MAC bytes 5-10 of the last printed frame
  static uint32_t lastMs = 0;
  int rssi;
  while (radio::rxPoll(buf, rssi)) {
    rxs.syncs++;
    uint8_t mac[MAC_LEN];
    bool ok = decodeRx(buf, mac);
    if (ok) rxs.valid++;
    if (sv.on) { surveyCount(ok, mac, rssi); continue; }
    if (!ok) continue;
    if (!memcmp(lastKey, mac + 5, 6) && millis() - lastMs < 2000) { lastMs = millis(); continue; }
    memcpy(lastKey, mac + 5, 6);
    lastMs = millis();
    rxs.shown++;
    out.printf("rx id %02X%02X seq %02X group %u code %02X b10 %02X b12 %02X rssi %d k %02X mhz %u\n",
               mac[5], mac[6], mac[7], mac[8], mac[9], mac[10], mac[12], rssi, checksumK(mac),
               radio::rxFreq());
  }
}

// ---- sending -----------------------------------------------------------------------------------
static void printTiming(const char *name, const radio::BurstStats &s) {
  if (!s.frames) return;
  out.printf("  %s ramp %lu/%lu/%lu frame %lu/%lu/%lu", name, s.rampMin, s.rampSum / s.frames, s.rampMax,
             s.frameMin, s.frameSum / s.frames, s.frameMax);
  if (s.frames > 1)
    out.printf(" slot %lu/%lu/%lu", s.slotMin, s.slotSum / (s.frames - 1), s.slotMax);
}

static void sendTap(uint8_t b9, uint8_t group) {
  if (sv.on) surveyFinish();
  txplan::Plan p;
  txplan::makePlan(cfg.chans, cfg.nChans, p);
  if (!p.nSlots) { out.println("err no frequency in use (freqs / only)"); return; }
  uint8_t seq = cfg.seq;
  int len = 0;
  for (int b = 0; b < p.nBands; b++) {
    uint8_t mac[MAC_LEN];
    buildMac(cfg.remote, seq, group, b9, b9 & 0x3F, p.bandK[b], mac);
    len = buildChips(mac, bufA[b], cfg.pre);
    buildMac(cfg.remote, seq, group, b9, 0x00, p.bandK[b], mac);
    buildChips(mac, bufB[b], cfg.pre);
  }
  radio::Slot slotsA[MAX_CHANS], slotsB[MAX_CHANS];
  for (int i = 0; i < p.nSlots; i++) {
    slotsA[i] = {p.mhz[i], bufA[p.band[i]]};
    slotsB[i] = {p.mhz[i], bufB[p.band[i]]};
  }

  led(true);
  radio::BurstStats a = radio::burst(slotsA, p.nSlots, len, cfg.aMs * 1000UL);
  radio::BurstStats b = radio::burst(slotsB, p.nSlots, len, cfg.bMs * 1000UL);
  led(false);
  cfg.seq++;
  rxRestart();

  uint32_t rounds = a.rounds + b.rounds;
  out.printf("ok sent seq %02X group %u code %02X  A %lu rounds %lu frames %lu ms  "
             "B %lu rounds %lu frames %lu ms  round %lu us  %d freqs %d bands  timing us min/avg/max:",
             seq, group, b9, a.rounds, a.frames, a.us / 1000, b.rounds, b.frames, b.us / 1000,
             (a.us + b.us) / (rounds ? rounds : 1), p.nSlots, p.nBands);
  printTiming("A", a);
  printTiming("B", b);
  out.println();
}

// ---- command parsing ---------------------------------------------------------------------------
static char *nextTok() { return strtok(nullptr, " \t,"); }

// the argument tokens a, b and all remaining ones (separated by space, tab or comma)
static int collect(char *a, char *b, char **toks, int max) {
  int n = 0;
  if (a && n < max) toks[n++] = a;
  if (b && n < max) toks[n++] = b;
  if (b)
    for (char *t; (t = nextTok());) {
      if (n == max) return -1;
      toks[n++] = t;
    }
  return n;
}

static bool parseHex(const char *s, long lo, long hi, long &v) {
  if (!s || !*s) return false;
  char *end;
  v = strtol(s, &end, 16);
  return *end == 0 && v >= lo && v <= hi;
}

static bool parseDec(const char *s, long lo, long hi, long &v) {
  if (!s || !*s) return false;
  char *end;
  v = strtol(s, &end, 10);
  return *end == 0 && v >= lo && v <= hi;
}

// optional group argument: missing -> default group
static bool groupArg(const char *s, uint8_t &g) {
  long v;
  if (!s) { g = cfg.group; return true; }
  if (!parseDec(s, 0, 4, v)) return false;
  g = v;
  return true;
}

static const uint8_t G_ON[5] = {0, 0x0C, 0x05, 0x06, 0x07};
static const uint8_t G_OFF[5] = {0, 0x19, 0x14, 0x15, 0x08};

static void help() {
  out.println("ok help: on [G] | off [G] | gon G | goff G | send B9hex [G] | seq [hex] | group G | "
              "id XXXX [B12] | power dBm | freqs [M[:K] ..|default] | only M ..|all | pre N | "
              "ams ms | bms ms | dump [B9] [G] | rx on|off | rxfreq M | rxstat | "
              "survey [s] [M|A-B ..] | survey stop | status");
}

static void cmdFreqs(char *a, char *b) {
  if (a && !strcmp(a, "default")) {
    cfg.nChans = txplan::defaultChans(cfg.chans);
  } else if (a) {
    char *toks[MAX_CHANS];
    int nt = collect(a, b, toks, MAX_CHANS);
    Chan c[MAX_CHANS];
    for (int i = 0; i < nt; i++)
      if (!txplan::parseChan(toks[i], c[i])) nt = -1;
    if (nt < 1) { out.println("err freqs M[:Khex] (2400-2483, max 8) | default"); return; }
    memcpy(cfg.chans, c, sizeof c);
    cfg.nChans = nt;
  }
  printStatus();
}

static void cmdOnly(char *a, char *b) {
  if (!a) { out.println("err only M [M ..] | all"); return; }
  if (!strcmp(a, "all")) {
    for (int i = 0; i < cfg.nChans; i++) cfg.chans[i].use = true;
    printStatus();
    return;
  }
  char *toks[MAX_CHANS];
  int nt = collect(a, b, toks, MAX_CHANS);
  if (nt < 1) { out.println("err only M [M ..] | all"); return; }
  bool use[MAX_CHANS] = {false};
  for (int j = 0; j < nt; j++) {
    long v;
    int hit = -1;
    if (parseDec(toks[j], 2400, 2483, v))
      for (int i = 0; i < cfg.nChans; i++)
        if (cfg.chans[i].mhz == v) hit = i;
    if (hit < 0) { out.printf("err only: %s is not in the frequency list (freqs)\n", toks[j]); return; }
    use[hit] = true;
  }
  for (int i = 0; i < cfg.nChans; i++) cfg.chans[i].use = use[i];
  printStatus();
}

static void cmdSurvey(char *a, char *b) {
  if (a && !strcmp(a, "stop")) {
    if (!sv.on) { out.println("err no survey running"); return; }
    surveyFinish();
    return;
  }
  long secs = 30;
  if (a && !parseDec(a, 1, 3600, secs)) { out.println("err survey [seconds] [M|A-B ..] | stop"); return; }
  uint16_t f[MAX_SURVEY];
  int n = 0;
  if (b) {
    for (char *t = b; t && n >= 0; t = nextTok()) n = txplan::addFreqSpec(t, f, n, MAX_SURVEY);
    if (n < 0) { out.println("err survey: M or A-B in 2400-2483"); return; }
  } else {
    const char *def[3] = {"2401-2411", "2439-2449", "2469-2479"};
    for (const char *t : def) n = txplan::addFreqSpec(t, f, n, MAX_SURVEY);
  }
  memset(sv.st, 0, sizeof sv.st);
  for (int i = 0; i < n; i++) {
    sv.st[i].mhz = f[i];
    sv.st[i].rssiMin = 0;
    sv.st[i].rssiMax = -200;
  }
  sv.n = n;
  sv.idx = 0;
  sv.on = true;
  sv.startMs = millis();
  sv.endMs = sv.startMs + secs * 1000;
  sv.nextMs = sv.startMs + SURVEY_DWELL_MS;
  radio::rxStart(f[0]);
  out.printf("ok survey %ld s over %d frequencies (%u-%u MHz), dwell %lu ms - press / hold remote buttons now\n",
             secs, n, f[0], f[n - 1], SURVEY_DWELL_MS);
}

static void command(char *line) {
  for (char *p = line; *p; p++) *p = tolower(*p);
  char *cmd = strtok(line, " \t");
  if (!cmd) return;
  char *a = nextTok();
  char *b = nextTok();
  long v;
  uint8_t g;

  if (!strcmp(cmd, "on") || !strcmp(cmd, "off")) {
    if (!groupArg(a, g)) { out.println("err group 0-4"); return; }
    sendTap(cmd[1] == 'n' ? 0x01 : 0x09, g);
  } else if (!strcmp(cmd, "gon") || !strcmp(cmd, "goff")) {
    if (!parseDec(a, 1, 4, v)) { out.println("err group 1-4"); return; }
    sendTap(cmd[2] == 'n' ? G_ON[v] : G_OFF[v], v);
  } else if (!strcmp(cmd, "send")) {
    if (!parseHex(a, 0, 0xFF, v)) { out.println("err send B9hex [G]"); return; }
    if (!groupArg(b, g)) { out.println("err group 0-4"); return; }
    sendTap(v, g);
  } else if (!strcmp(cmd, "seq")) {
    if (a) {
      if (!parseHex(a, 0, 0xFF, v)) { out.println("err seq 00-FF"); return; }
      cfg.seq = v;
    }
    out.printf("ok seq %02X\n", cfg.seq);
  } else if (!strcmp(cmd, "group")) {
    if (!parseDec(a, 0, 4, v)) { out.println("err group 0-4"); return; }
    cfg.group = v;
    out.printf("ok group %u\n", cfg.group);
  } else if (!strcmp(cmd, "id")) {
    if (!parseHex(a, 0, 0xFFFF, v) || strlen(a) != 4) { out.println("err id XXXX [B12]"); return; }
    long b12 = cfg.remote.b12;
    if (b && !parseHex(b, 0, 0xFF, b12)) { out.println("err b12 00-FF"); return; }
    cfg.remote.id[0] = v >> 8;
    cfg.remote.id[1] = v & 0xFF;
    cfg.remote.b12 = b12;
    out.printf("ok id %02X%02X b12 %02X\n", cfg.remote.id[0], cfg.remote.id[1], cfg.remote.b12);
  } else if (!strcmp(cmd, "power")) {
    if (!parseDec(a, -40, 8, v) || !radio::validPower(v)) {
      out.println("err power: 8 7 6 5 4 3 2 0 -4 -8 -12 -16 -20 -40");
      return;
    }
    cfg.power = v;
    radio::setPower(cfg.power);
    out.printf("ok power %d dBm\n", cfg.power);
  } else if (!strcmp(cmd, "freqs")) {
    cmdFreqs(a, b);
  } else if (!strcmp(cmd, "only")) {
    cmdOnly(a, b);
  } else if (!strcmp(cmd, "pre")) {
    if (!parseDec(a, 1, MAX_PRE_SYMBOLS, v)) { out.printf("err pre 1-%d\n", MAX_PRE_SYMBOLS); return; }
    cfg.pre = v;
    printStatus();
  } else if (!strcmp(cmd, "ams") || !strcmp(cmd, "bms")) {
    if (!parseDec(a, 0, 3000, v)) { out.println("err ms 0-3000"); return; }
    (cmd[0] == 'a' ? cfg.aMs : cfg.bMs) = v;
    printStatus();
  } else if (!strcmp(cmd, "dump")) {
    long b9 = 0x09;
    if (a && !parseHex(a, 0, 0xFF, b9)) { out.println("err dump [B9] [G]"); return; }
    if (!groupArg(b, g)) { out.println("err group 0-4"); return; }
    txplan::Plan p;
    txplan::makePlan(cfg.chans, cfg.nChans, p);
    if (!p.nBands) { out.println("err no frequency in use (freqs / only)"); return; }
    for (int k = 0; k < p.nBands; k++) {
      uint8_t mac[MAC_LEN];
      buildMac(cfg.remote, cfg.seq, g, b9, b9 & 0x3F, p.bandK[k], mac);
      int len = buildChips(mac, bufA[0], cfg.pre);
      out.printf("ok dump k %02X mhz", p.bandK[k]);
      for (int i = 0; i < p.nSlots; i++)
        if (p.band[i] == k) out.printf(" %u", p.mhz[i]);
      out.print(" mac "); printHex(mac, MAC_LEN);
      out.print(" chips "); printHex(bufA[0], len);
      out.println();
    }
  } else if (!strcmp(cmd, "rx")) {
    if (!a || (strcmp(a, "on") && strcmp(a, "off"))) { out.println("err rx on|off"); return; }
    cfg.rx = !strcmp(a, "on");
    if (!sv.on) rxRestart();
    printStatus();
  } else if (!strcmp(cmd, "rxfreq")) {
    if (!parseDec(a, 2400, 2483, v)) { out.println("err rxfreq 2400-2483"); return; }
    cfg.rxFreq = v;
    if (!sv.on) rxRestart();
    printStatus();
  } else if (!strcmp(cmd, "rxstat")) {
    out.printf("ok rxstat syncs %lu valid %lu shown %lu\n", rxs.syncs, rxs.valid, rxs.shown);
  } else if (!strcmp(cmd, "survey")) {
    cmdSurvey(a, b);
  } else if (!strcmp(cmd, "status")) {
    printStatus();
  } else if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) {
    help();
  } else {
    out.printf("err unknown command '%s' (help)\n", cmd);
  }
}

// ---- Arduino ------------------------------------------------------------------------------------
void setup() {
  NRF_P0->DIRSET = 1u << LED_PIN_NRF;
  led(false);
  cfg.nChans = txplan::defaultChans(cfg.chans);
  Serial.begin(115200);
  Serial1.setPins(UART_RX_PIN, UART_TX_PIN);
  Serial1.begin(115200);
  uint32_t t = millis();
  while (!Serial && millis() - t < 3000) delay(10);
  radio::init(cfg.power);
  rxRestart();
  out.println("# LUMARO TX nRF52840 - sends only on command. Type help.");
  printStatus();
}

struct LineReader {
  char buf[160];
  int len = 0;
  void poll(Stream &s) {
    while (s.available()) {
      char c = s.read();
      if (c == '\r' || c == '\n') {
        buf[len] = 0;
        if (len) command(buf);
        len = 0;
      } else if (len < (int)sizeof buf - 1) {
        buf[len++] = c;
      }
    }
  }
};
static LineReader usbIn, uartIn;

void loop() {
  usbIn.poll(Serial);
  uartIn.poll(Serial1);
  rxHandle();
  surveyStep();
  delay(1);
}
