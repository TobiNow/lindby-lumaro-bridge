// Lindby Lumaro transmitter - nRF52840 (Pro Micro nRF52840 / nice!nano compatible)
//
// Sends Lindby Lumaro remote frames like the original remote: each frame on all configured
// frequencies in turn, back to back (~8.4 ms per round of 6), first ~140 ms of type A frames
// (byte 10 = code), then ~600 ms of type B frames (byte 10 = 00), same counter.
// Nothing is sent on its own: only on a command over USB serial.
//
// Line commands (115200 baud, end with Enter; numbers in hex unless noted):
//   on [G]  off [G]        ON (01) / OFF (09), group G (0-4, default: current group)
//   gon G   goff G         group button G ON / OFF (G1 0C/19, G2 05/14, G3 06/15, G4 07/08)
//   send B9 [G]            any code byte (e.g. 14 = G2 OFF, 85 = held G2 ON)
//   seq [N]                show / set the next counter value (hex)
//   group G                default group (0-4)
//   id XXXX [B12]          remote ID (MAC bytes 5-6) and byte 12, e.g. id 2EA5 F8
//   power DBM              TX power in dBm (decimal): 8 7 6 5 4 3 2 0 -4 -8 -12 -16 -20 -40
//   freqs [M,M,...]        show / set the frequency list in MHz (decimal, 2400-2483)
//   ams N  bms N           duration of the A / B part in ms (decimal)
//   dump [B9] [G]          print MAC and chip bytes (nothing is sent)
//   rx on|off              receiving (default on): every new frame heard -> one "rx ..." line
//   rxfreq M               receive frequency in MHz (decimal, default 2404)
//   rxstat                 receive counters (sync matches, valid frames)
//   status  help
// Answers: "ok ..." or "err ...", one line each. Received frames come as
//   rx id 2EA5 seq 79 group 2 code 05 b10 05 b12 F8 rssi -61
// (one line per new id/seq/code; repeats of the same tap are counted, not printed).
#include <Arduino.h>
#include <Adafruit_TinyUSB.h>   // USB serial (PlatformIO links it only when included)
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "lumaro_frame.h"
#include "radio.h"

using namespace lumaro;

static const int LED_PIN_NRF = 15;           // P0.15, blue LED on nice!nano-style boards
static const int MAX_FREQS = 8;

struct Config {
  Remote remote = {{0x2E, 0xA5}, 0xF8};      // remote 1
  uint8_t seq = 0;
  uint8_t group = 2;
  uint16_t aMs = 140;
  uint16_t bMs = 600;
  int8_t power = 8;
  uint16_t freqs[MAX_FREQS] = {2404, 2407, 2442, 2445, 2472, 2475};
  uint8_t nFreqs = 6;
  bool rx = true;
  uint16_t rxFreq = 2404;
};
static Config cfg;

static uint8_t chipsA[CHIP_BYTES];           // RAM buffers: the radio reads them by DMA
static uint8_t chipsB[CHIP_BYTES];

struct RxStats {
  uint32_t syncs = 0;      // packets after a sync match (incl. noise)
  uint32_t valid = 0;      // PHR + CRC right
  uint32_t shown = 0;      // printed as new
};
static RxStats rxs;

static void led(bool on) {
  if (on) NRF_P0->OUTSET = 1u << LED_PIN_NRF;
  else NRF_P0->OUTCLR = 1u << LED_PIN_NRF;
}

static void printHex(const uint8_t *d, int n) {
  for (int i = 0; i < n; i++) Serial.printf("%02X", d[i]);
}

static void printStatus() {
  Serial.printf("ok status id %02X%02X b12 %02X seq %02X group %u power %d dBm A %u ms B %u ms freqs ",
                cfg.remote.id[0], cfg.remote.id[1], cfg.remote.b12, cfg.seq, cfg.group, cfg.power,
                cfg.aMs, cfg.bMs);
  for (int i = 0; i < cfg.nFreqs; i++) Serial.printf("%s%u", i ? "," : "", cfg.freqs[i]);
  Serial.printf(" rx %s %u MHz\n", cfg.rx ? "on" : "off", cfg.rxFreq);
}

static void rxRestart() {
  if (cfg.rx) radio::rxStart(cfg.rxFreq);
  else radio::rxStop();
}

// one line per new (id, seq, group, b9, b10); frames of the same tap repeat for ~0.8 s
static void rxHandle() {
  static uint8_t buf[RX_BYTES];
  static uint8_t lastKey[6] = {0};          // MAC bytes 5-10 of the last printed frame
  static uint32_t lastMs = 0;
  int rssi;
  while (radio::rxPoll(buf, rssi)) {
    rxs.syncs++;
    uint8_t mac[MAC_LEN];
    if (!decodeRx(buf, mac)) continue;
    rxs.valid++;
    if (!memcmp(lastKey, mac + 5, 6) && millis() - lastMs < 2000) { lastMs = millis(); continue; }
    memcpy(lastKey, mac + 5, 6);
    lastMs = millis();
    rxs.shown++;
    Serial.printf("rx id %02X%02X seq %02X group %u code %02X b10 %02X b12 %02X rssi %d\n",
                  mac[5], mac[6], mac[7], mac[8], mac[9], mac[10], mac[12], rssi);
  }
}

static void sendTap(uint8_t b9, uint8_t group) {
  uint8_t mac[MAC_LEN];
  uint8_t seq = cfg.seq;
  buildMac(cfg.remote, seq, group, b9, b9 & 0x3F, mac);
  buildChips(mac, chipsA);
  buildMac(cfg.remote, seq, group, b9, 0x00, mac);
  buildChips(mac, chipsB);

  led(true);
  radio::BurstStats a = radio::burst(chipsA, cfg.freqs, cfg.nFreqs, cfg.aMs * 1000UL);
  radio::BurstStats b = radio::burst(chipsB, cfg.freqs, cfg.nFreqs, cfg.bMs * 1000UL);
  led(false);
  cfg.seq++;
  rxRestart();

  Serial.printf("ok sent seq %02X group %u code %02X  A %lu rounds %lu frames %lu ms  "
                "B %lu rounds %lu frames %lu ms  round %lu us\n",
                seq, group, b9, a.rounds, a.frames, a.us / 1000, b.rounds, b.frames, b.us / 1000,
                (a.us + b.us) / (a.rounds + b.rounds ? a.rounds + b.rounds : 1));
}

// ---- command parsing ---------------------------------------------------------------------------
static char *nextTok() { return strtok(nullptr, " \t,"); }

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
  Serial.println("ok help: on [G] | off [G] | gon G | goff G | send B9hex [G] | seq [hex] | group G | "
                 "id XXXX [B12] | power dBm | freqs [M,M,..] | ams ms | bms ms | dump [B9] [G] | "
                 "rx on|off | rxfreq M | rxstat | status");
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
    if (!groupArg(a, g)) { Serial.println("err group 0-4"); return; }
    sendTap(cmd[1] == 'n' ? 0x01 : 0x09, g);
  } else if (!strcmp(cmd, "gon") || !strcmp(cmd, "goff")) {
    if (!parseDec(a, 1, 4, v)) { Serial.println("err group 1-4"); return; }
    sendTap(cmd[2] == 'n' ? G_ON[v] : G_OFF[v], v);
  } else if (!strcmp(cmd, "send")) {
    if (!parseHex(a, 0, 0xFF, v)) { Serial.println("err send B9hex [G]"); return; }
    if (!groupArg(b, g)) { Serial.println("err group 0-4"); return; }
    sendTap(v, g);
  } else if (!strcmp(cmd, "seq")) {
    if (a) {
      if (!parseHex(a, 0, 0xFF, v)) { Serial.println("err seq 00-FF"); return; }
      cfg.seq = v;
    }
    Serial.printf("ok seq %02X\n", cfg.seq);
  } else if (!strcmp(cmd, "group")) {
    if (!parseDec(a, 0, 4, v)) { Serial.println("err group 0-4"); return; }
    cfg.group = v;
    Serial.printf("ok group %u\n", cfg.group);
  } else if (!strcmp(cmd, "id")) {
    if (!parseHex(a, 0, 0xFFFF, v) || strlen(a) != 4) { Serial.println("err id XXXX [B12]"); return; }
    long b12 = cfg.remote.b12;
    if (b && !parseHex(b, 0, 0xFF, b12)) { Serial.println("err b12 00-FF"); return; }
    cfg.remote.id[0] = v >> 8;
    cfg.remote.id[1] = v & 0xFF;
    cfg.remote.b12 = b12;
    Serial.printf("ok id %02X%02X b12 %02X\n", cfg.remote.id[0], cfg.remote.id[1], cfg.remote.b12);
  } else if (!strcmp(cmd, "power")) {
    if (!parseDec(a, -40, 8, v) || !radio::validPower(v)) {
      Serial.println("err power: 8 7 6 5 4 3 2 0 -4 -8 -12 -16 -20 -40");
      return;
    }
    cfg.power = v;
    radio::setPower(cfg.power);
    Serial.printf("ok power %d dBm\n", cfg.power);
  } else if (!strcmp(cmd, "freqs")) {
    if (a) {
      uint16_t f[MAX_FREQS];
      int n = 0;
      char *toks[MAX_FREQS + 1];
      int nt = 0;
      toks[nt++] = a;
      if (b) toks[nt++] = b;
      while (nt <= MAX_FREQS && (toks[nt] = nextTok())) nt++;
      for (int i = 0; i < nt; i++) {
        if (n == MAX_FREQS || !parseDec(toks[i], 2400, 2483, v)) { Serial.println("err freqs 2400-2483, max 8"); return; }
        f[n++] = v;
      }
      memcpy(cfg.freqs, f, sizeof f);
      cfg.nFreqs = n;
    }
    printStatus();
  } else if (!strcmp(cmd, "ams") || !strcmp(cmd, "bms")) {
    if (!parseDec(a, 0, 3000, v)) { Serial.println("err ms 0-3000"); return; }
    (cmd[0] == 'a' ? cfg.aMs : cfg.bMs) = v;
    printStatus();
  } else if (!strcmp(cmd, "dump")) {
    long b9 = 0x09;
    if (a && !parseHex(a, 0, 0xFF, b9)) { Serial.println("err dump [B9] [G]"); return; }
    if (!groupArg(b, g)) { Serial.println("err group 0-4"); return; }
    uint8_t mac[MAC_LEN];
    buildMac(cfg.remote, cfg.seq, g, b9, b9 & 0x3F, mac);
    buildChips(mac, chipsA);
    Serial.print("ok dump mac "); printHex(mac, MAC_LEN);
    Serial.print(" chips "); printHex(chipsA, CHIP_BYTES);
    Serial.println();
  } else if (!strcmp(cmd, "rx")) {
    if (!a || (strcmp(a, "on") && strcmp(a, "off"))) { Serial.println("err rx on|off"); return; }
    cfg.rx = !strcmp(a, "on");
    rxRestart();
    printStatus();
  } else if (!strcmp(cmd, "rxfreq")) {
    if (!parseDec(a, 2400, 2483, v)) { Serial.println("err rxfreq 2400-2483"); return; }
    cfg.rxFreq = v;
    rxRestart();
    printStatus();
  } else if (!strcmp(cmd, "rxstat")) {
    Serial.printf("ok rxstat syncs %lu valid %lu shown %lu\n", rxs.syncs, rxs.valid, rxs.shown);
  } else if (!strcmp(cmd, "status")) {
    printStatus();
  } else if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) {
    help();
  } else {
    Serial.printf("err unknown command '%s' (help)\n", cmd);
  }
}

// ---- Arduino ------------------------------------------------------------------------------------
void setup() {
  NRF_P0->DIRSET = 1u << LED_PIN_NRF;
  led(false);
  Serial.begin(115200);
  uint32_t t = millis();
  while (!Serial && millis() - t < 3000) delay(10);
  radio::init(cfg.power);
  rxRestart();
  Serial.println("# LUMARO TX nRF52840 - sends only on command. Type help.");
  printStatus();
}

void loop() {
  static char buf[128];
  static int len = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\r' || c == '\n') {
      buf[len] = 0;
      if (len) command(buf);
      len = 0;
    } else if (len < (int)sizeof buf - 1) {
      buf[len++] = c;
    }
  }
  rxHandle();
  delay(1);
}
