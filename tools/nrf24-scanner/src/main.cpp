// nRF24 SCANNER + LAMP TX - ESP32-S3 + nRF24L01+(PA+LNA)
// Same wiring as lindby-velua-rf-bridge/tools/nrf24-button-recorder. The nRF24 never transmits.
// Parts of this file (SPI register helpers, wiring) are adapted from lindby-velua-rf-bridge by
// HenrikBiscuit (MIT License, https://github.com/HenrikBiscuit/lindby-velua-rf-bridge); its notice is in
// LICENSE-lindby-velua-rf-bridge. Everything else: MIT, see the repository's LICENSE.
// Transmitting (only on command) is done by the ESP32-S3's own Bluetooth® LE radio, see lamp_tx.cpp.
//
// TX keys (nothing is ever sent automatically):
//        O = send ON, F = send OFF, with group prefix: 2O = ON for group 2, 0O / O = no group
//        T = tx settings   d / 2d = print the frame + BLE data that would be sent (no sending)
//        <n>q = next sequence counter (decimal 0-255)   $<hex>; = remote ID (4 hex) or ID+byte12 (6 hex)
//        <n>k = whitening offset (PDU bytes before the data)   <n>w = BLE channel index (0 = 2404 MHz)
//        <n>e = advertising events per send   <n>m = anonymous 0/1   <n>P = power 0-9 (-24 dBm + 3n, max +3 dBm)
//        <n>L = preamble symbols (2-16)   <n>E = type-A events before the type-B events (0 = only B)
//        <n>g = group for K   <n>K = send button code n (decimal, e.g. 20K = 0x14 = G2 OFF)
//        Every send = one "tap" like the real remote: type A frames (b10 = code), then type B (b10 = 00)
//
// Mode SWEEP (default): steps through channels 0-83 (2400-2483 MHz) and samples the
//   nRF24's "received power detector" (RPD, > -64 dBm) on each. Every 250 ms one line:
//     S <ms> |<84 chars, one per channel>|  top: ch(hits) ...
//   ' ' = nothing, '.' ':' '+' '#' = more and more hits. Hold a remote button -> its
//   channels light up. 't' prints totals since the last 'z'.
//
// Mode CAPTURE: listens on one channel with a preamble-like address and CRC off, so it also
//   receives packets of unknown protocols. Prints every non-zero 32-byte payload:
//     P <ms> ch<ch> <rate> <addr> <64 hex>
//
// Keys:  s = sweep   p = capture   x = pause
//        <number>c = set channel (e.g. 48c)   + / - = channel +1 / -1
//        r = data rate 250k/1M/2M   a = capture address 00AA/0055/AAAAAA/555555/custom
//        @<hex>; = custom capture address, 2-5 bytes in on-air order (e.g. @EBE85F75;)
//        &<hex>; = second custom address on pipe 1, same length as @ (P lines show which one matched)
//        t = sweep totals   z = clear totals   ? = status
#include <Arduino.h>
#include <SPI.h>
#include "lamp_tx.h"

#define PIN_SCK   12
#define PIN_MISO  13
#define PIN_MOSI  11
#define PIN_CSN   10
#define PIN_CE     9
#define PIN_IRQ   14

SPISettings spiCfg(4000000, MSBFIRST, SPI_MODE0);

enum Mode { SWEEP, CAPTURE, IDLE };
static Mode mode = SWEEP;
static uint8_t channel = 2;
static uint8_t rateIdx = 0;                              // 0=250k 1=1M 2=2M
static const uint8_t RATE_REG[3] = {0x21, 0x01, 0x09};   // 250k/1M/2M, RF_PWR -18 dBm (lowest; receive only), bit0 (clone)
static const char *RATE_NAME[3] = {"250k", "1M", "2M"};

struct AddrPat { uint8_t aw; uint8_t len; uint8_t air[5]; char name[11]; };
static AddrPat PATS[] = {
  {0x00, 2, {0x00, 0xAA}, "00AA"},           // SETUP_AW=0: undocumented 2-byte address
  {0x00, 2, {0x00, 0x55}, "0055"},
  {0x01, 3, {0xAA, 0xAA, 0xAA}, "AAAAAA"},
  {0x01, 3, {0x55, 0x55, 0x55}, "555555"},
  {0x00, 0, {0}, ""},                        // custom, set with @<hex>;  (2-5 bytes, on-air order)
};
static const int NPATS = sizeof(PATS) / sizeof(PATS[0]);
static const int CUSTOM = NPATS - 1;
static bool hexEntry = false;
static char hexBuf[11];
static int hexLen = 0;
static int hexTarget = 0;                    // 0 = pipe 0 (@), 1 = pipe 1 (&)
static uint8_t addr2[5];                     // optional second capture address on pipe 1 (same length)
static uint8_t addr2Len = 0;
static char addr2Name[11] = "";
static uint8_t patIdx = 0;
static long numArg = -1;
static bool idEntry = false;                 // $<hex>; -> TX remote ID
static uint8_t txGroup = 0;                  // group for K

// ---- low level -------------------------------------------------------------------------------
static uint8_t readReg(uint8_t r) {
  SPI.beginTransaction(spiCfg); digitalWrite(PIN_CSN, LOW);
  SPI.transfer(r & 0x1F); uint8_t v = SPI.transfer(0xFF);
  digitalWrite(PIN_CSN, HIGH); SPI.endTransaction(); return v;
}
static void writeReg(uint8_t r, uint8_t v) {
  SPI.beginTransaction(spiCfg); digitalWrite(PIN_CSN, LOW);
  SPI.transfer(0x20 | (r & 0x1F)); SPI.transfer(v);
  digitalWrite(PIN_CSN, HIGH); SPI.endTransaction();
}
static void writeBuf(uint8_t r, const uint8_t *b, int n) {
  SPI.beginTransaction(spiCfg); digitalWrite(PIN_CSN, LOW);
  SPI.transfer(0x20 | (r & 0x1F)); for (int i = 0; i < n; i++) SPI.transfer(b[i]);
  digitalWrite(PIN_CSN, HIGH); SPI.endTransaction();
}
static void command(uint8_t c) {
  SPI.beginTransaction(spiCfg); digitalWrite(PIN_CSN, LOW);
  SPI.transfer(c); digitalWrite(PIN_CSN, HIGH); SPI.endTransaction();
}
static void readPayload(uint8_t *b) {
  SPI.beginTransaction(spiCfg); digitalWrite(PIN_CSN, LOW);
  SPI.transfer(0x61); for (int i = 0; i < 32; i++) b[i] = SPI.transfer(0xFF);
  digitalWrite(PIN_CSN, HIGH); SPI.endTransaction();
}

// Common receive setup. In capture mode the address is one of PATS; in sweep mode it doesn't matter.
static void configure() {
  digitalWrite(PIN_CE, LOW);
  writeReg(0x00, 0x00);
  writeReg(0x01, 0x00);                  // no auto-ack
  writeReg(0x04, 0x00);                  // no retries
  writeReg(0x06, RATE_REG[rateIdx]);
  writeReg(0x05, channel);
  writeReg(0x1C, 0x00); writeReg(0x1D, 0x00);
  const AddrPat &p = PATS[patIdx];
  writeReg(0x03, p.aw);
  uint8_t reg[5];                        // register holds the on-air address LSByte first
  for (int i = 0; i < p.len; i++) reg[i] = p.air[p.len - 1 - i];
  writeBuf(0x0A, reg, p.len);
  writeReg(0x11, 32);
  if (patIdx == CUSTOM && addr2Len == p.len) {   // second address on pipe 1
    uint8_t reg2[5];
    for (int i = 0; i < p.len; i++) reg2[i] = addr2[p.len - 1 - i];
    writeBuf(0x0B, reg2, p.len);
    writeReg(0x12, 32);
    writeReg(0x02, 0x03);                // pipes 0 + 1
  } else {
    writeReg(0x02, 0x01);                // pipe 0 only
  }
  writeReg(0x00, 0x03);                  // PWR_UP + PRIM_RX, CRC off
  delay(5);
  command(0xE2);                         // flush RX
  writeReg(0x07, 0x70);
}

static void status() {
  bool p1 = patIdx == CUSTOM && addr2Len == PATS[CUSTOM].len;
  Serial.printf("# mode %s  ch %u (%u MHz)  rate %s  addr %s%s%s  | CONFIG 0x%02X RF_SETUP 0x%02X SETUP_AW 0x%02X\n",
                mode == SWEEP ? "SWEEP" : mode == CAPTURE ? "CAPTURE" : "PAUSED",
                channel, 2400 + channel, RATE_NAME[rateIdx], PATS[patIdx].name, p1 ? " p1 " : "", p1 ? addr2Name : "",
                readReg(0x00), readReg(0x06), readReg(0x03));
}

// ---- sweep -----------------------------------------------------------------------------------
static const int NCH = 84;                // channels 0-83 = 2400-2483 MHz (the legal 2.4 GHz band)
static uint16_t winHits[NCH];
static uint32_t totHits[NCH];
static uint32_t winSweeps = 0, totSweeps = 0, lastLine = 0;
static int linesSinceHeader = 1000;

static void header() {
  char lab[NCH + 1]; memset(lab, ' ', NCH); lab[NCH] = 0;
  for (int c = 0; c < NCH; c += 10) { char t[5]; int n = snprintf(t, sizeof t, "%d", c); memcpy(lab + c, t, min(n, NCH - c)); }
  char rul[NCH + 1];
  for (int c = 0; c < NCH; c++) rul[c] = c % 10 == 0 ? '|' : c % 5 == 0 ? ':' : '.';
  rul[NCH] = 0;
  Serial.printf("# sweep %s, channel = MHz - 2400\n", RATE_NAME[rateIdx]);
  Serial.printf("            %s\n            %s\n", lab, rul);
}

static void sweepOnce() {
  for (int c = 0; c < NCH; c++) {
    digitalWrite(PIN_CE, LOW);
    writeReg(0x05, c);
    digitalWrite(PIN_CE, HIGH);
    delayMicroseconds(200);              // PLL settle (130 us) + RPD needs > 40 us in RX
    digitalWrite(PIN_CE, LOW);
    if (readReg(0x09) & 0x01) { winHits[c]++; totHits[c]++; }
  }
  command(0xE2); writeReg(0x07, 0x70);   // drop anything that matched by chance
  winSweeps++; totSweeps++;
}

static void sweepLine() {
  if (linesSinceHeader >= 40) { header(); linesSinceHeader = 0; }
  char row[NCH + 1];
  int top[3] = {-1, -1, -1};
  for (int c = 0; c < NCH; c++) {
    uint16_t h = winHits[c];
    row[c] = h == 0 ? ' ' : h == 1 ? '.' : h == 2 ? ':' : h <= 4 ? '+' : '#';
    for (int k = 0; k < 3; k++) {
      if (h && (top[k] < 0 || h > winHits[top[k]])) {
        for (int m = 2; m > k; m--) top[m] = top[m - 1];
        top[k] = c; break;
      }
    }
  }
  row[NCH] = 0;
  Serial.printf("S %8lu |%s| n=%lu", millis(), row, winSweeps);
  for (int k = 0; k < 3; k++) if (top[k] >= 0) Serial.printf(" %d(%u)", top[k], winHits[top[k]]);
  Serial.println();
  linesSinceHeader++;
  memset(winHits, 0, sizeof winHits); winSweeps = 0;
}

static void totals() {
  Serial.printf("# totals over %lu sweeps (channel: hits, %% of sweeps), top 25:\n", totSweeps);
  bool used[NCH] = {false};
  for (int k = 0; k < 25; k++) {
    int best = -1;
    for (int c = 0; c < NCH; c++) if (!used[c] && totHits[c] && (best < 0 || totHits[c] > totHits[best])) best = c;
    if (best < 0) break;
    used[best] = true;
    Serial.printf("#   ch %3d (%u MHz): %6lu  %5.1f%%\n", best, 2400 + best, totHits[best],
                  totSweeps ? 100.0 * totHits[best] / totSweeps : 0.0);
  }
}

// ---- capture ---------------------------------------------------------------------------------
static uint32_t capCount = 0, capZero = 0, lastStat = 0;

static void captureStep() {
  uint8_t st = readReg(0x07);
  if (st == 0x00 || st == 0xFF || !(st & 0x40)) return;   // no packet (or radio not answering)
  for (int n = 0; n < 3; n++) {
    uint8_t pipe = (readReg(0x07) >> 1) & 0x07;        // pipe of the payload at the FIFO head
    if (pipe == 7) break;
    uint8_t b[32];
    readPayload(b);
    bool zero = true; for (int i = 0; i < 32; i++) if (b[i]) { zero = false; break; }
    if (zero) capZero++;
    else {
      capCount++;
      Serial.printf("P %8lu ch%u %s %s ", millis(), channel, RATE_NAME[rateIdx], pipe == 1 ? addr2Name : PATS[patIdx].name);
      for (int i = 0; i < 32; i++) Serial.printf("%02X", b[i]);
      Serial.println();
    }
    uint8_t fifo = readReg(0x17);
    if (fifo == 0xFF || (fifo & 0x01)) break;            // RX FIFO empty
  }
  writeReg(0x07, 0x40);
}

// ---- main ------------------------------------------------------------------------------------
static void enterMode(Mode m) {
  mode = m;
  configure();
  if (mode == CAPTURE) { digitalWrite(PIN_CE, HIGH); capCount = capZero = 0; lastStat = millis(); }
  if (mode == SWEEP) { linesSinceHeader = 1000; memset(winHits, 0, sizeof winHits); winSweeps = 0; lastLine = millis(); }
  status();
}

void setup() {
  pinMode(PIN_CE, OUTPUT); digitalWrite(PIN_CE, LOW);
  pinMode(PIN_IRQ, INPUT_PULLUP);
  pinMode(PIN_CSN, OUTPUT); digitalWrite(PIN_CSN, HIGH);
  Serial.begin(921600);
  delay(1500);
  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, PIN_CSN);
  delay(150);
  Serial.println("\nNRF24 SCANNER (receive only) + LAMP TX via BLE (only on command)");
  configure();
  Serial.printf("CONFIG 0x%02X RF_SETUP 0x%02X (expect 0x03 / 0x21 or 0x20)\n", readReg(0x00), readReg(0x06));
  Serial.println("Keys: s=sweep p=capture x=pause | <n>c=channel +/-=ch+-1 | r=rate a=addr @<hex>;=custom addr &<hex>;=2nd addr | t=totals z=clear ?=status");
  txInit();
  txStatus();
  Serial.println("TX keys: O=ON F=OFF (2O = group 2) | T=tx status d=dump | <n>q seq, $<hex>; id, <n>k offset, <n>w chan, <n>e events, <n>m anon, <n>P power, <n>L preamble");
  enterMode(SWEEP);
}

void loop() {
  while (Serial.available()) {
    char c = Serial.read();
    if (hexEntry) {                          // @<hex>; -> custom address, on-air byte order
      if (isxdigit((unsigned char)c) && hexLen < 10) { hexBuf[hexLen++] = toupper(c); continue; }
      hexEntry = false;
      if (hexTarget == 1) {                    // &<hex>; -> second address (pipe 1), same length as @
        if (hexLen % 2 == 0 && patIdx == CUSTOM && hexLen / 2 == PATS[CUSTOM].len) {
          addr2Len = hexLen / 2;
          for (int i = 0; i < addr2Len; i++) { char t[3] = {hexBuf[2 * i], hexBuf[2 * i + 1], 0}; addr2[i] = strtoul(t, nullptr, 16); }
          memcpy(addr2Name, hexBuf, hexLen); addr2Name[hexLen] = 0;
          enterMode(CAPTURE);
        } else Serial.println("# &<hex>; needs a custom @ address of the same length first");
        continue;
      }
      if (hexLen % 2 == 0 && hexLen >= 4) {
        AddrPat &p = PATS[CUSTOM];
        p.len = hexLen / 2;
        p.aw = p.len - 2;                    // 2 bytes -> 0 (undocumented), 3 -> 1, 4 -> 2, 5 -> 3
        for (int i = 0; i < p.len; i++) { char t[3] = {hexBuf[2 * i], hexBuf[2 * i + 1], 0}; p.air[i] = strtoul(t, nullptr, 16); }
        memcpy(p.name, hexBuf, hexLen); p.name[hexLen] = 0;
        if (addr2Len != p.len) addr2Len = 0;   // pipe-1 address only valid with the same length
        patIdx = CUSTOM;
        enterMode(CAPTURE);
      } else Serial.println("# address must be 2-5 bytes, e.g. @EBE85F75;");
      continue;
    }
    if (idEntry) {                           // $<hex>; -> remote ID (+ optional byte 12)
      if (isxdigit((unsigned char)c) && hexLen < 6) { hexBuf[hexLen++] = toupper(c); continue; }
      idEntry = false;
      if (hexLen == 4 || hexLen == 6) {
        uint8_t v[3];
        for (int i = 0; i < hexLen / 2; i++) { char t[3] = {hexBuf[2 * i], hexBuf[2 * i + 1], 0}; v[i] = strtoul(t, nullptr, 16); }
        tx.id[0] = v[0]; tx.id[1] = v[1]; if (hexLen == 6) tx.b12 = v[2];
        txStatus();
      } else Serial.println("# ID must be 4 or 6 hex digits, e.g. $2EA5; or $2EA5F8;");
      continue;
    }
    if (c == '$') { idEntry = true; hexLen = 0; continue; }
    if (c == '@' || c == '&') { hexEntry = true; hexTarget = c == '&'; hexLen = 0; continue; }
    if (c >= '0' && c <= '9') { numArg = (numArg < 0 ? 0 : numArg * 10) + (c - '0'); continue; }
    switch (c) {
      case 's': enterMode(SWEEP); break;
      case 'p': enterMode(CAPTURE); break;
      case 'x': digitalWrite(PIN_CE, LOW); mode = IDLE; status(); break;
      case 'c':
        if (numArg >= 0 && numArg < NCH) { channel = numArg; enterMode(mode == IDLE ? CAPTURE : mode); }
        else Serial.println("# channel must be 0-83, e.g. 48c");
        break;
      case '+': channel = channel < NCH - 1 ? channel + 1 : channel; enterMode(mode == IDLE ? CAPTURE : mode); break;
      case '-': channel = channel > 0 ? channel - 1 : 0; enterMode(mode == IDLE ? CAPTURE : mode); break;
      case 'r': rateIdx = (rateIdx + 1) % 3; enterMode(mode == IDLE ? SWEEP : mode); break;
      case 'a':
        patIdx = (patIdx + 1) % NPATS;
        if (patIdx == CUSTOM && PATS[CUSTOM].len == 0) patIdx = 0;
        enterMode(mode == IDLE ? CAPTURE : mode);
        break;
      case 't': totals(); break;
      case 'z': memset(totHits, 0, sizeof totHits); totSweeps = 0; Serial.println("# totals cleared"); break;
      case '?': status(); txStatus(); break;
      // ---- TX (BLE) ----
      case 'O': case 'F': {
        long g = numArg < 0 ? 0 : numArg;
        if (g > 4) { Serial.println("# group must be 0-4"); break; }
        txSend((uint8_t)g, c == 'O' ? 0x01 : 0x09);
        break;
      }
      case 'g': if (numArg >= 0 && numArg <= 4) txGroup = numArg; Serial.printf("# tx group %u\n", txGroup); break;
      case 'K': if (numArg >= 1 && numArg <= 63) txSend(txGroup, (uint8_t)numArg); else Serial.println("# code must be 1-63 (decimal)"); break;
      case 'd': txDump(numArg < 0 ? 0 : (uint8_t)numArg, 0x01); break;
      case 'T': txStatus(); break;
      case 'q': if (numArg >= 0 && numArg < 256) tx.seq = numArg; txStatus(); break;
      case 'k': if (numArg >= 0 && numArg < 64) tx.offset = numArg; txStatus(); break;
      case 'w': if (numArg >= 0 && numArg <= 36) { tx.chan = numArg; txReconfigure(); } txStatus(); break;
      case 'e': if (numArg >= 1 && numArg <= 255) tx.events = numArg; txStatus(); break;
      case 'E': if (numArg >= 0 && numArg <= 255) tx.eventsA = numArg; txStatus(); break;
      case 'm': if (numArg == 0 || numArg == 1) { tx.anon = numArg; txReconfigure(); } txStatus(); break;
      case 'P': if (numArg >= 0 && numArg <= 9) { tx.power = numArg; txReconfigure(); } txStatus(); break;   // max +3 dBm: below 10 mW EIRP (BNetzA Vfg. 91/2025, 57a)
      case 'L': if (numArg >= 2 && numArg <= 16) tx.pre = numArg; txStatus(); break;
      default: break;
    }
    numArg = -1;
  }

  if (mode == SWEEP) {
    sweepOnce();
    if (millis() - lastLine >= 250) { sweepLine(); lastLine = millis(); }
  } else if (mode == CAPTURE) {
    captureStep();
    if (millis() - lastStat >= 2000) {
      Serial.printf("# ch%u %s %s: %lu packets in 2 s%s\n", channel, RATE_NAME[rateIdx], PATS[patIdx].name,
                    capCount, capZero ? " (+ all-zero reads: check power!)" : "");
      capCount = capZero = 0; lastStat = millis();
    }
  }
}
