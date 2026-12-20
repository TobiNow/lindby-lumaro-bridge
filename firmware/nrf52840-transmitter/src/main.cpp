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
// and on the hardware UART for the ESP32 (TX = P0.06, RX = P0.08); answers go to both. Lines longer
// than 159 characters are refused as a whole ("err line too long"). A line may end in "*XX", a
// checksum (XOR of all bytes before the '*', 2 hex digits); a wrong one -> "err checksum".
//   on [G]  off [G]        ON (01) / OFF (09), group G (0-4, default: current group)
//   gon G   goff G         group button G ON / OFF (G1 0C/19, G2 05/14, G3 06/15, G4 07/08)
//   send B9 [G [ID [B12]]] any code byte (e.g. 14 = G2 OFF, 85 = held G2 ON); optionally as remote ID
//                          with byte 12 for this send only (e.g. send 05 2 5F29 F4); default: "id"
//   send B9 G ID B12 SEQ*XX  the ESP32's form: also sets the counter (hex) for this press; needs the
//                          checksum. Errors then carry "seq SEQ" so the ESP32 can match them.
//   hold B9 G MS [ID [B12]] hold the button for MS ms (decimal 100-10000) like the remote: code for
//                          0.3 s, code|80 until 2.5 s, code|C0 after, each stage the next counter, then
//                          B frames. Answer "ok held seq S1-S2 group G code C id .. b12 .. hold MS ms ..."
//   hold B9 G MS ID B12 SEQ*XX  the ESP32's form (as send)
//   seq [N]                show / set the next counter value (hex)
//   group G                default group (0-4)
//   id XXXX [B12]          remote ID (MAC bytes 5-6) and byte 12, e.g. id 2EA5 F8
//   power DBM              TX power in dBm (decimal): the chip's steps 8 7 6 5 4 3 2 0 -4 -8 -12 -16 -20 -40
//                          up to the cap set at build time (txlimit.h, LUMARO_TX_POWER_CAP_DBM,
//                          default 0 dBm = 1 mW, also the boot default). Stay below 10 mW EIRP
//                          including antenna gain (BNetzA Vfg. 91/2025, band 57a).
//   freqs [M[:K] ...]      show / set the frequency list (MHz decimal 2402-2480, max 8) with the
//                          checksum constant K (hex) per entry; without :K the band default
//                          (2404/2407 56, 2442/2445 7C, 2472/2475 9A, else 52 + MHz - 2400).
//                          "freqs default" = the measured 6. Setting the list uses all entries.
//   only M [M ...] | all   transmit on this subset of the list only (e.g. "only 2404")
//   pre N                  preamble length in symbols (decimal 1-24, remote: 8)
//   ams N  bms N           duration of the A / B part in ms (decimal)
//   dump [B9] [G]          print MAC and chip bytes per band (nothing is sent)
//   rx on|off              receiving (default off: the nRF52840 cannot receive the remote, the
//                          nRF24 on the ESP32 does that; kept for diagnostics): "rx ..." lines
//   rxfreq M               receive frequency in MHz (decimal, default 2404)
//   rxstat                 receive counters (sync matches, valid frames)
//   survey [S] [M|A-B ...] receive survey for S seconds (decimal, default 30): hops over the
//                          frequencies (default 2401-2411 2439-2449 2469-2479), 100 ms each,
//                          counts valid frames, RSSI and K per frequency, then prints a table.
//   survey stop            end early (prints the table)
//   rxcfg [ble|nrf] [sfd|pre] [0-3]   receive diagnostics (default ble sfd 0): radio mode (BLE 1M or
//                          Nordic 1M, the nRF24-compatible receiver), sync pattern (SFD, or the preamble
//                          "0 0" that the nRF24 used) and sync bit order (0 = documented, 1 = bytes
//                          bit-reversed, 2 = byte order reversed, 3 = both). Sending is not affected.
//                          "sync HEX": own sync pattern of 2-5 bytes (time order, MSB first); short ones
//                          also trigger on noise (promiscuous capture). Status / raw lines show it as x<HEX>.
//                          "inv" / "norm": sync on the inverted chips (polarity check), data inverted back.
//   rxraw on|off           print every packet after a sync match as "raw ..." (USB only, max 5/s)
//   rxstat [clear]         receive counters
//   rssi [S] [M|A-B ...]   signal level for S seconds (default 10) over the frequencies (default
//                          2400-2480), 9 ms each per pass, independent of any sync pattern; prints
//                          "rssi M max X mean Y hot N" per frequency (hot = samples >= -70 dBm)
//   bursts [S] [M] [dBm]   energy bursts on one frequency (default 10 s, 2407 MHz, >= -75 dBm), sampled
//                          continuously: prints "burst <start us> <length us> <max dBm>" per burst. The
//                          remote: ~1340 us bursts at multiples of 8160 us (independent of any sync).
//   bletest [S] [37|38|39] receive ordinary BLE advertising for S seconds (default 10, channel 37):
//                          proves the receive path with packets of known format; prints up to 8
//                          "ble addr .. type .. rssi .." lines and the CRC ok / error counts
//   ver                    firmware and UART protocol version and the limits:
//                          "ok ver fw 2.1.0 proto 2 power-cap 0 dBm air-cap 11000 ms budget 300000 ms
//                          per 600 s softdevice ok fwupdate 1"; the ESP32 checks "proto" at start
//   fw info | begin SIZE CRC32 VERSION | data OFFSET HEX CRC16 | end | install | abort
//                          firmware update over this line (fwupdate.h; tools/nrf_uart_update.py).
//                          While an update is open, sending is refused ("err fw update open").
//   status  help
// Transmit limits (txlimit.h): one command may be on air for at most 11 s (a 10 s hold + the B
// part); "err airtime" otherwise. All commands together get 300 s of air time per sliding 600 s;
// a command that does not fit is refused before anything is sent: "err busy [seq S] retry N ms".
// Nothing is sent if the SoftDevice in flash does not match this build ("err softdevice ...").
// A watchdog (4 s) resets the chip if it hangs; radio waits have timeouts ("err radio timeout").
// Answers: "ok ..." or "err ...", one line each. Received frames come as
//   rx id 2EA5 seq 79 group 2 code 05 b10 05 b12 F8 rssi -61 k 56 mhz 2404
// (one line per new id/seq/code; repeats of the same tap are counted, not printed; the fields up
// to rssi keep their order because the ESPHome side parses them).
#include "arduino_fw.h"        // Arduino core + TinyUSB (USB serial)
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "fwupdate.h"
#include "lumaro_frame.h"
#include "radio.h"
#include "txlimit.h"
#include "txplan.h"

using namespace lumaro;
using txplan::Chan;
using txplan::MAX_CHANS;

static const int LED_PIN_NRF = 15;           // P0.15, blue LED on nice!nano-style boards
static const int UART_TX_PIN = 11;           // Arduino pin 11 = P0.06 (Feather pin map)
static const int UART_RX_PIN = 12;           // Arduino pin 12 = P0.08

// USB: written only as far as the PC takes it. If the port is open but nobody reads it, the USB
// buffer stays full; then output to USB is dropped (after 20 ms) instead of blocking, so the
// UART answers to the ESP32 are never delayed. It resumes as soon as there is room again.
static bool usbStalled = false;
static void usbWrite(const uint8_t *b, size_t n) {
  if (!Serial) return;                       // no program has the port open
  size_t done = 0;
  uint32_t t0 = millis();
  while (done < n) {
    int room = Serial.availableForWrite();
    if (room > 0) {
      size_t k = (size_t)room < n - done ? (size_t)room : n - done;
      Serial.write(b + done, k);
      done += k;
      usbStalled = false;
      t0 = millis();
    } else if (usbStalled || millis() - t0 > 20) {
      usbStalled = true;
      return;
    } else {
      yield();                               // let the USB stack send
    }
  }
}

// every answer goes to USB and to the UART (the ESP32 reads the UART)
class DualOut : public Print {
 public:
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *b, size_t n) override {
    usbWrite(b, n);
    Serial1.write(b, n);
    return n;
  }
};
static DualOut out;

class UsbOut : public Print {                // USB only (raw receive lines)
 public:
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *b, size_t n) override {
    usbWrite(b, n);
    return n;
  }
};
static UsbOut usbOut;

struct Config {
  Remote remote = {{0x2E, 0xA5}, 0xF8};      // remote 1
  uint8_t seq = 0;
  uint8_t group = 2;
  uint16_t aMs = 140;
  uint16_t bMs = 600;
  int8_t power = txlimit::TX_POWER_DEFAULT_DBM;   // dBm, 0 dBm = 1 mW; `power` up to the build-time cap
  Chan chans[MAX_CHANS];
  uint8_t nChans = 0;
  uint8_t pre = PRE_SYMBOLS;
  bool rx = false;           // the nRF52840 cannot receive the remote (docs/research-log.md); diagnostics only
  uint16_t rxFreq = 2404;
  bool rxNrf = false;        // receive diagnostics (rxcfg)
  bool rxPre = false;
  uint8_t rxOrder = 0;
  uint8_t rxCustom[5] = {0};                  // diagnostics: own sync pattern (rxcfg sync HEX)
  uint8_t rxCustomLen = 0;                    // 0 = none (use sfd / pre)
  bool rxInv = false;                         // diagnostics: sync and data with inverted chips
  bool rxRaw = false;
};
static Config cfg;

// RAM buffers (the radio reads them by DMA): one frame per band (rebuilt for every part)
static uint8_t bufA[MAX_CHANS][MAX_CHIP_BYTES];

static txlimit::AirBudget budget;            // air time of all commands, sliding window
static board::SdInfo sd;                     // SoftDevice check at boot (transmitting needs ok)
static bool radioOk = false;                 // radio::init answered
static fwupdate::Updater fw(board::flash()); // firmware update over USB / UART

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

static const char *syncName();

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
  out.printf(" rx %s %u MHz cfg %s %s %u%s%s%s cap %d dBm air %lu/%lu ms%s\n", cfg.rx ? "on" : "off", cfg.rxFreq,
             cfg.rxNrf ? "nrf" : "ble", syncName(), cfg.rxOrder, cfg.rxInv ? " inv" : "", cfg.rxRaw ? " raw" : "",
             sv.on ? " (survey running)" : "", txlimit::TX_POWER_CAP_DBM, (unsigned long)budget.used(millis()),
             (unsigned long)txlimit::AIR_BUDGET_MS, sd.ok ? "" : " SOFTDEVICE MISMATCH, not sending");
}

// name of the sync in status / raw lines: sfd, pre or x<hex>
static const char *syncName() {
  static char buf[12];
  if (!cfg.rxCustomLen) return cfg.rxPre ? "pre" : "sfd";
  buf[0] = 'x';
  for (int i = 0; i < cfg.rxCustomLen; i++) snprintf(buf + 1 + 2 * i, 3, "%02X", cfg.rxCustom[i]);
  return buf;
}

// receive configuration -> radio (takes effect at the next rxStart)
static void applyRxConfig() {
  radio::RxConfig c;
  c.nrfMode = cfg.rxNrf;
  c.order = cfg.rxOrder;
  c.len = radio::RX_MAX_BYTES;
  c.syncLen = 5;
  if (cfg.rxCustomLen) {
    memcpy(c.sync, cfg.rxCustom, cfg.rxCustomLen);
    c.syncLen = cfg.rxCustomLen;
  } else if (cfg.rxPre) {
    uint8_t mac[MAC_LEN] = {0}, chips[CHIP_BYTES];
    buildChips(mac, chips);
    memcpy(c.sync, chips, 5);                // symbol 0 + first 8 chips of the next symbol 0
  } else {
    rxSync(c.sync);                          // symbol 7 + first 8 chips of symbol A (SFD)
  }
  if (cfg.rxInv)
    for (int i = 0; i < 5; i++) c.sync[i] = ~c.sync[i];
  radio::rxConfigure(c);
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
static void printRaw(const uint8_t *buf, int rssi) {
  static uint32_t lastMs = 0;
  if (millis() - lastMs < 200) return;       // max 5 lines per second, USB only (keeps the UART free)
  lastMs = millis();
  usbOut.printf("raw mhz %u rssi %d cfg %s %s %u %s", radio::rxFreq(), rssi, cfg.rxNrf ? "nrf" : "ble",
                syncName(), cfg.rxOrder, cfg.rxInv ? "inv " : "");
  for (int i = 0; i < radio::RX_MAX_BYTES; i++) usbOut.printf("%02X", buf[i]);
  usbOut.println();
}

static void rxHandle() {
  static uint8_t buf[radio::RX_MAX_BYTES];
  static uint8_t lastKey[6] = {0};          // MAC bytes 5-10 of the last printed frame
  static uint32_t lastMs = 0;
  int rssi;
  while (radio::rxPoll(buf, rssi)) {
    rxs.syncs++;
    if (cfg.rxRaw) printRaw(buf, rssi);       // as received (not inverted back)
    if (cfg.rxInv)
      for (int i = 0; i < radio::RX_MAX_BYTES; i++) buf[i] = ~buf[i];
    uint8_t mac[MAC_LEN];
    bool ok = !cfg.rxPre && !cfg.rxCustomLen && decodeRx(buf, mac);   // with the preamble sync the PC decodes the raw lines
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
// one A part (byte 10 = code) of `us` microseconds for every band, for stage code b9 / counter seq
static radio::BurstStats sendPart(const txplan::Plan &p, const Remote &r, uint8_t seq, uint8_t group, uint8_t b9,
                                  uint8_t b10, uint32_t us, int &len) {
  for (int b = 0; b < p.nBands; b++) {
    uint8_t mac[MAC_LEN];
    buildMac(r, seq, group, b9, b10, p.bandK[b], mac);
    len = buildChips(mac, bufA[b], cfg.pre);
  }
  radio::Slot slots[MAX_CHANS];
  for (int i = 0; i < p.nSlots; i++) slots[i] = {p.mhz[i], bufA[p.band[i]]};
  return radio::burst(slots, p.nSlots, len, us);
}

static void addStats(radio::BurstStats &sum, const radio::BurstStats &s) {
  sum.frames += s.frames;
  sum.rounds += s.rounds;
  sum.us += s.us;
  sum.fault |= s.fault;
}

// Hold stages like the original remote (2026-12-18 recordings): the code for ~0.3 s, then
// code | 0x80 until ~2.5 s, then code | 0xC0; each stage with the next counter value; all
// stages are type A frames (byte 10 = code); after the release type B frames (byte 10 = 00) with
// the last stage's code and counter.
static const uint32_t HOLD_STAGE1_MS = 300;
static const uint32_t HOLD_STAGE2_MS = 2500;
static const uint32_t HOLD_MAX_MS = 10000;

// One button press as remote r: holdMs = 0 -> tap (A part ams, B part bms), else a hold of holdMs.
// seqSet >= 0: counter for this press (the ESP32's form); errors then carry " seq XX".
// All checks come first: a refused command sends nothing.
static void sendPress(uint8_t b9, uint8_t group, uint32_t holdMs, const Remote &r, int seqSet = -1) {
  char tag[16] = "";
  if (seqSet >= 0) snprintf(tag, sizeof tag, " seq %02X", (unsigned)(seqSet & 0xFF));
  if (fw.active()) { out.printf("err fw update open%s: not sending (fw abort)\n", tag); return; }
  if (!sd.ok) { out.printf("err softdevice%s: %s\n", tag, sd.msg); return; }
  if (!radioOk) { out.printf("err radio%s: not responding at boot, not sending\n", tag); return; }
  txplan::Plan p;
  txplan::makePlan(cfg.chans, cfg.nChans, p);
  if (!p.nSlots) { out.printf("err no frequency in use (freqs / only)%s\n", tag); return; }
  uint32_t planned = txlimit::plannedAirMs(cfg.aMs, cfg.bMs, holdMs);
  if (planned > txlimit::AIR_CMD_MAX_MS) {
    out.printf("err airtime%s: %lu ms planned > %lu ms per command (ams/bms/hold)\n", tag, (unsigned long)planned,
               (unsigned long)txlimit::AIR_CMD_MAX_MS);
    return;
  }
  uint32_t now = millis(), retry;
  if (!budget.allow(now, planned, retry)) {
    out.printf("err busy%s retry %lu ms (air time %lu of %lu ms per %lu s used)\n", tag, (unsigned long)retry,
               (unsigned long)budget.used(now), (unsigned long)txlimit::AIR_BUDGET_MS,
               (unsigned long)(txlimit::AIR_WINDOW_MS / 1000));
    return;
  }
  if (seqSet >= 0) cfg.seq = seqSet;
  if (sv.on) surveyFinish();
  uint8_t code = b9 & 0x3F;
  uint8_t first = cfg.seq, seq = cfg.seq, lastB9 = b9;
  int len = 0;
  radio::BurstStats a = {}, b = {};
  led(true);
  if (!holdMs) {
    a = sendPart(p, r, seq, group, b9, code, cfg.aMs * 1000UL, len);
  } else {
    const uint8_t flags[3] = {0x00, 0x80, 0xC0};
    const uint32_t ends[3] = {HOLD_STAGE1_MS, HOLD_STAGE2_MS, HOLD_MAX_MS};
    uint32_t done = 0;
    for (int st = 0; st < 3 && done < holdMs && !a.fault; st++) {
      uint32_t until = holdMs < ends[st] ? holdMs : ends[st];
      lastB9 = code | flags[st];
      seq = first + st;
      addStats(a, sendPart(p, r, seq, group, lastB9, code, (until - done) * 1000UL, len));
      done = until;
    }
  }
  if (!a.fault) b = sendPart(p, r, seq, group, lastB9, 0x00, cfg.bMs * 1000UL, len);
  led(false);
  budget.spend(millis(), (a.us + b.us + 999) / 1000);
  cfg.seq = seq + 1;
  rxRestart();
  if (a.fault || b.fault) {
    out.printf("err radio timeout%s: stopped after %lu frames, radio reset\n", tag,
               (unsigned long)(a.frames + b.frames));
    return;
  }

  uint32_t rounds = a.rounds + b.rounds;
  if (holdMs)
    out.printf("ok held seq %02X-%02X group %u code %02X id %02X%02X b12 %02X  hold %lu ms  A %lu frames %lu ms  "
               "B %lu frames %lu ms  round %lu us\n",
               first, seq, group, code, r.id[0], r.id[1], r.b12, holdMs, a.frames, a.us / 1000, b.frames,
               b.us / 1000, (a.us + b.us) / (rounds ? rounds : 1));
  else
    out.printf("ok sent seq %02X group %u code %02X id %02X%02X b12 %02X  A %lu rounds %lu frames %lu ms  "
               "B %lu rounds %lu frames %lu ms  round %lu us  %d freqs %d bands\n",
               first, group, b9, r.id[0], r.id[1], r.b12, a.rounds, a.frames, a.us / 1000, b.rounds, b.frames,
               b.us / 1000, (a.us + b.us) / (rounds ? rounds : 1), p.nSlots, p.nBands);
}

static void sendTap(uint8_t b9, uint8_t group) { sendPress(b9, group, 0, cfg.remote); }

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

// strict: only hex digits / decimal digits (with an optional '-'); no "0x", '+' or spaces
static bool parseHex(const char *s, long lo, long hi, long &v) { return txlimit::parseNum(s, 16, lo, hi, v); }
static bool parseDec(const char *s, long lo, long hi, long &v) { return txlimit::parseNum(s, 10, lo, hi, v); }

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

// optional remote after a send command: "XXXX [B12]" (default: the configured remote)
static bool remoteArg(const char *idTok, const char *b12Tok, Remote &r) {
  r = cfg.remote;
  if (!idTok) return true;
  long v, b12 = r.b12;
  if (!parseHex(idTok, 0, 0xFFFF, v) || strlen(idTok) != 4) return false;
  if (b12Tok && !parseHex(b12Tok, 0, 0xFF, b12)) return false;
  r.id[0] = v >> 8;
  r.id[1] = v & 0xFF;
  r.b12 = b12;
  return true;
}

static void help() {
  out.println("ok help: on [G] | off [G] | gon G | goff G | send B9hex [G [ID [B12]]] | "
              "hold B9hex G ms [ID [B12]] | seq [hex] | group G | "
              "id XXXX [B12] | power dBm | freqs [M[:K] ..|default] | only M ..|all | pre N | "
              "ams ms | bms ms | dump [B9] [G] | rx on|off | rxfreq M | rxstat | "
              "survey [s] [M|A-B ..] | survey stop | rxcfg [ble|nrf] [sfd|pre|sync HEX] [0-3] [norm|inv] | "
              "rxraw on|off | rssi [s] [M|A-B ..] | bletest [s] [37|38|39] | bursts [s] [M] [dBm] | status | ver | "
              "fw info|begin|data|end|install|abort");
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
    if (nt < 1) { out.println("err freqs M[:Khex] (2402-2480, max 8) | default"); return; }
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
    if (parseDec(toks[j], txplan::TX_MHZ_MIN, txplan::TX_MHZ_MAX, v))   // transmit range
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

// ---- receive-path diagnostics -------------------------------------------------------------------
static void cmdRssi(char *a, char *b) {
  long secs = 10;
  if (a && !parseDec(a, 1, 600, secs)) { out.println("err rssi [seconds] [M|A-B ..]"); return; }
  static radio::RssiStat st[MAX_SURVEY];
  uint16_t f[MAX_SURVEY];
  int n = 0;
  if (b) {
    for (char *t = b; t && n >= 0; t = nextTok()) n = txplan::addFreqSpec(t, f, n, MAX_SURVEY);
    if (n < 0) { out.println("err rssi: M or A-B in 2400-2483"); return; }
  } else {
    n = txplan::addFreqSpec("2400-2480", f, 0, MAX_SURVEY);
  }
  if (sv.on) surveyFinish();
  const int HOT = -70;
  for (int i = 0; i < n; i++) st[i] = {f[i], -200, 0, 0, 0};
  uint32_t t0 = millis();
  int passes = 0;
  while (millis() - t0 < (uint32_t)secs * 1000) {
    if (!radio::rssiPass(st, n, 9000, HOT)) {
      out.println("err radio timeout (rssi stopped, radio reset)");
      rxRestart();
      return;
    }
    passes++;
  }
  for (int i = 0; i < n; i++)
    out.printf("rssi %u max %d mean %ld hot %lu\n", st[i].mhz, st[i].maxDbm,
               st[i].n ? st[i].sum / (int32_t)st[i].n : 0, st[i].hot);
  out.printf("ok rssi %ld s, %d frequencies, %d passes, 9 ms each (dBm; hot = samples >= %d dBm)\n",
             secs, n, passes, HOT);
  rxRestart();
}

static void cmdBleTest(char *a, char *b) {
  long secs = 10, ch = 37;
  if ((a && !parseDec(a, 1, 600, secs)) || (b && !parseDec(b, 37, 39, ch))) {
    out.println("err bletest [seconds] [37|38|39]");
    return;
  }
  if (sv.on) surveyFinish();
  radio::BleStats s = radio::bleTest((uint8_t)ch, secs * 1000);
  if (s.fault) out.println("err radio timeout (radio reset)");
  for (int i = 0; i < s.nAddr; i++) {
    const uint8_t *d = s.addr[i];
    out.printf("ble addr %02X:%02X:%02X:%02X:%02X:%02X type %u rssi %d\n", d[5], d[4], d[3], d[2], d[1], d[0],
               s.type[i], s.rssi[i]);
  }
  out.printf("ok bletest ch %ld %ld s crc-ok %lu crc-err %lu rssi-max %d addresses %u\n", ch, secs, s.ok,
             s.crcErr, s.ok ? s.rssiMax : 0, s.nAddr);
  rxRestart();
}

static void cmdBursts(char *a, char *b, char *c) {
  long secs = 10, mhz = 2407, thr = -75;
  if ((a && !parseDec(a, 1, 60, secs)) || (b && !parseDec(b, 2400, 2483, mhz)) || (c && !parseDec(c, -100, -20, thr))) {
    out.println("err bursts [seconds 1-60] [MHz] [dBm]");
    return;
  }
  if (sv.on) surveyFinish();
  static radio::Burst bl[radio::MAX_BURSTS];
  uint32_t samples = 0;
  int n = radio::burstLog((uint16_t)mhz, secs * 1000, (int)thr, bl, radio::MAX_BURSTS, samples);
  if (n < 0) {
    out.println("err radio timeout (bursts stopped, radio reset)");
    rxRestart();
    return;
  }
  for (int i = 0; i < n; i++) out.printf("burst %lu %u %d\n", bl[i].startUs, bl[i].lenUs, bl[i].maxDbm);
  out.printf("ok bursts %ld MHz %ld s threshold %ld dBm bursts %d%s samples %lu\n", mhz, secs, thr, n,
             n >= radio::MAX_BURSTS ? " (buffer full)" : "", samples);
  rxRestart();
}

// firmware update: answer, and on "fw install" copy the image and restart (does not return)
static void fwCommand(char *args, bool checked) {
  char reply[200];
  fwupdate::Action act = fw.command(args, checked, millis(), reply, sizeof reply);
  out.println(reply);
  if (act != fwupdate::Action::INSTALL) return;
  if (sv.on) surveyFinish();
  radio::rxStop();
  Serial1.flush();                            // the answer must be out before the copy
  uint32_t t0 = millis();
  while (millis() - t0 < 100) {
    board::wdtFeed();
    delay(5);
  }
  board::install(fw.size());
}

// checked = the line ended in a right checksum (see stripChecksum)
static void command(char *line, bool checked) {
  for (char *p = line; *p; p++) *p = tolower(*p);
  if (!strncmp(line, "fw", 2) && (line[2] == 0 || line[2] == ' ' || line[2] == '\t')) {
    fwCommand(line + 2, checked);
    return;
  }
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
  } else if (!strcmp(cmd, "send") || !strcmp(cmd, "hold")) {
    bool hold = cmd[0] == 'h';
    char *msTok = hold ? nextTok() : nullptr;
    char *idTok = nextTok();
    char *b12Tok = idTok ? nextTok() : nullptr;
    char *seqTok = b12Tok ? nextTok() : nullptr;
    char *extra = seqTok ? nextTok() : nullptr;
    long sq = -1, ms = 0;
    if (seqTok && !parseHex(seqTok, 0, 0xFF, sq)) sq = -1;
    char tag[16] = "";
    if (sq >= 0) snprintf(tag, sizeof tag, " seq %02X", (unsigned)(sq & 0xFF));
    if (seqTok && (sq < 0 || extra)) { out.printf("err %s: SEQ = 2 hex digits, nothing after it\n", cmd); return; }
    if (seqTok && !checked) { out.printf("err checksum%s: the form with SEQ needs the *XX checksum\n", tag); return; }
    if (!hold) {
      if (!parseHex(a, 0, 0xFF, v)) { out.printf("err send B9hex [G [ID [B12 [SEQ]]]]%s\n", tag); return; }
      if (!groupArg(b, g)) { out.printf("err group 0-4%s\n", tag); return; }
    } else if (!parseHex(a, 0, 0xFF, v) || !b || !groupArg(b, g) || !parseDec(msTok, 100, HOLD_MAX_MS, ms)) {
      out.printf("err hold B9hex G ms(100-%lu) [ID [B12 [SEQ]]]%s\n", HOLD_MAX_MS, tag);
      return;
    }
    Remote r;
    if (!remoteArg(idTok, b12Tok, r)) { out.printf("err %s: ID = 4 hex digits, B12 = 2 hex digits%s\n", cmd, tag); return; }
    if (hold) sendPress(v & 0x3F, g, ms, r, sq);
    else sendPress(v, g, 0, r, sq);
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
      char list[64];
      txlimit::powerList(list, sizeof list);
      out.printf("err power: %s (cap %d dBm, set at build time)\n", list, txlimit::TX_POWER_CAP_DBM);
      return;
    }
    radio::setPower(v);
    cfg.power = radio::power();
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
    if (a && !strcmp(a, "clear")) rxs = RxStats();
    out.printf("ok rxstat syncs %lu valid %lu shown %lu cfg %s %s %u%s\n", rxs.syncs, rxs.valid, rxs.shown,
               cfg.rxNrf ? "nrf" : "ble", syncName(), cfg.rxOrder, cfg.rxInv ? " inv" : "");
  } else if (!strcmp(cmd, "rxcfg")) {
    char *toks[5];
    int nt = collect(a, b, toks, 5);
    if (nt < 0) { out.println("err rxcfg: at most 5 settings"); return; }
    for (int i = 0; i < nt; i++) {
      if (!strcmp(toks[i], "ble")) cfg.rxNrf = false;
      else if (!strcmp(toks[i], "nrf")) cfg.rxNrf = true;
      else if (!strcmp(toks[i], "sfd")) { cfg.rxPre = false; cfg.rxCustomLen = 0; }
      else if (!strcmp(toks[i], "pre")) { cfg.rxPre = true; cfg.rxCustomLen = 0; }
      else if (!strcmp(toks[i], "sync") && i + 1 < nt) {
        const char *h = toks[++i];
        int len = strlen(h);
        if (len < 4 || len > 10 || len % 2) { out.println("err rxcfg sync: 2-5 bytes hex"); return; }
        for (int j = 0; j < len / 2; j++) {
          char two[3] = {h[2 * j], h[2 * j + 1], 0};
          long x;
          if (!parseHex(two, 0, 0xFF, x)) { out.println("err rxcfg sync: 2-5 bytes hex"); return; }
          cfg.rxCustom[j] = x;
        }
        cfg.rxCustomLen = len / 2;
      }
      else if (!strcmp(toks[i], "inv")) cfg.rxInv = true;
      else if (!strcmp(toks[i], "norm")) cfg.rxInv = false;
      else if (parseDec(toks[i], 0, 3, v)) cfg.rxOrder = v;
      else { out.println("err rxcfg [ble|nrf] [sfd|pre|sync HEX] [0-3] [norm|inv]"); return; }
    }
    applyRxConfig();
    if (!sv.on) rxRestart();
    printStatus();
  } else if (!strcmp(cmd, "rxraw")) {
    if (!a || (strcmp(a, "on") && strcmp(a, "off"))) { out.println("err rxraw on|off"); return; }
    cfg.rxRaw = !strcmp(a, "on");
    printStatus();
  } else if (!strcmp(cmd, "survey")) {
    cmdSurvey(a, b);
  } else if (!strcmp(cmd, "rssi")) {
    cmdRssi(a, b);
  } else if (!strcmp(cmd, "bursts")) {
    cmdBursts(a, b, nextTok());
  } else if (!strcmp(cmd, "bletest")) {
    cmdBleTest(a, b);
  } else if (!strcmp(cmd, "status")) {
    printStatus();
  } else if (!strcmp(cmd, "ver")) {
    out.printf("ok ver fw %s proto %d power-cap %d dBm air-cap %lu ms budget %lu ms per %lu s softdevice %s "
               "fwupdate %d\n",
               LUMARO_TX_FW_VERSION, txlimit::PROTO_VERSION, txlimit::TX_POWER_CAP_DBM,
               (unsigned long)txlimit::AIR_CMD_MAX_MS, (unsigned long)txlimit::AIR_BUDGET_MS,
               (unsigned long)(txlimit::AIR_WINDOW_MS / 1000), sd.ok ? "ok" : "mismatch", fwupdate::UPDATE_PROTO);
  } else if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) {
    help();
  } else {
    out.printf("err unknown command '%s' (help)\n", cmd);
  }
}

// ---- Arduino ------------------------------------------------------------------------------------
void setup() {
  board::wdtStart();                         // first: a soft reset (e.g. from the bootloader) keeps it running
  NRF_P0->DIRSET = 1u << LED_PIN_NRF;
  led(false);
  cfg.nChans = txplan::defaultChans(cfg.chans);
  Serial.begin(115200);
  Serial1.setPins(UART_RX_PIN, UART_TX_PIN);
  Serial1.begin(115200);
  uint32_t t = millis();
  while (!Serial && millis() - t < 3000) {
    board::wdtFeed();
    delay(10);
  }
  sd = board::softdeviceCheck();
  radioOk = radio::init(cfg.power);
  cfg.power = radio::power();
  applyRxConfig();
  rxRestart();
  out.printf("# LUMARO TX nRF52840 fw %s proto %d - sends only on command. Type help.\n", LUMARO_TX_FW_VERSION,
             txlimit::PROTO_VERSION);
  if (!sd.ok) out.printf("err softdevice: %s - transmitting is disabled\n", sd.msg);
  if (!radioOk) out.println("err radio: the crystal or the radio did not respond - transmitting is disabled");
  printStatus();
}

// One line per command. An overlong line is refused as a whole (nothing of it is executed).
struct LineReader {
  char buf[160];
  int len = 0;
  bool overflow = false;
  void poll(Stream &s) {
    while (s.available()) {
      char c = s.read();
      if (c == '\r' || c == '\n') {
        buf[len] = 0;
        if (overflow) {
          out.printf("err line too long (max %d characters), ignored\n", (int)sizeof buf - 1);
        } else if (len) {
          int cs = txlimit::stripChecksum(buf);
          if (cs < 0) out.println("err checksum: wrong or malformed *XX, line ignored");
          else command(buf, cs > 0);
        }
        len = 0;
        overflow = false;
      } else if (len < (int)sizeof buf - 1) {
        buf[len++] = c;
      } else {
        overflow = true;
      }
    }
  }
};
static LineReader usbIn, uartIn;

void loop() {
  board::wdtFeed();
  usbIn.poll(Serial);
  uartIn.poll(Serial1);
  char reply[80];
  if (fw.tick(millis(), reply, sizeof reply)) out.println(reply);
  rxHandle();
  surveyStep();
  delay(1);
}
