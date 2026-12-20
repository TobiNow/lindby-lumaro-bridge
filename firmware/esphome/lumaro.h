// Helpers for lumaro-bridge.yaml (no ESPHome ids here, so everything can be tested on a PC):
//  - parse the nRF52840's answer lines ("ok sent ...", "ok held ...") and simulated "rx ..." lines
//  - lamp slots: a slot = one lamp (group) = a learned remote (ID + byte 12) and its group
//  - a model of each lamp group (on/off, brightness step, colour step) that follows every button
//    press (ours and the original remote's)
//  - a planner that picks the next button press to bring a group from its estimated state to the
//    state wanted in Home Assistant (sliders), using presets as jump points and +/- steps.
//
// Lamp behaviour (observed with the original remote, 2026-12-18):
//  - brightness: 15 steps; presets 10 / 20 / 50 / 75 %; "+" above 75 % up to the maximum
//  - colour: 20 steps; WW = warmest, CW = ~25 % towards cold, DL = bluer, CDL = coldest
//  - brightness and colour are independent; holding +/-/warmer/colder fades
//  - extra taps at either end do nothing; after power-on: 100 %, warmest
//  - ED (easy dim) dims to a low level; lock locks the remote; M ON/OFF = memory function
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace lumaro {

// ---------------------------------------------------------------- button codes
enum Code : int {
  ON = 0x01, DL = 0x02, COLDER = 0x03, LOCK = 0x04, OFF = 0x09, M_OFF = 0x0A, NIGHT = 0x0B,
  B10 = 0x10, PLUS = 0x11, WARMER = 0x12, B20 = 0x16, CW = 0x17, MINUS = 0x18, B50 = 0x1A,
  WW = 0x1B, ED = 0x1C, B75 = 0x1D, M_ON = 0x1E, CDL = 0x1F,
};
static const int GROUP_ON[5] = {0, 0x0C, 0x05, 0x06, 0x07};
static const int GROUP_OFF[5] = {0, 0x19, 0x14, 0x15, 0x08};

// ---------------------------------------------------------------- line parsing
struct Frame {
  char id[8] = {0};
  int seq = 0, group = 0, code = 0, b10 = 0, rssi = 0;
};

// "rx id 2EA5 seq 79 group 2 code 05 ..."  (a press of an original remote; the rest is ignored)
inline bool parse_rx(const std::string &l, Frame &f) {
  f.b10 = f.rssi = 0;
  return sscanf(l.c_str(), "rx id %7s seq %x group %d code %x", f.id, &f.seq, &f.group, &f.code) == 4;
}

// "ok sent seq 7A group 2 code 14 id 2EA5 b12 F8 ..."  (our own tap is done; older firmware: no id)
inline bool parse_sent(const std::string &l, Frame &f) {
  f.id[0] = 0;
  int n = sscanf(l.c_str(), "ok sent seq %x group %d code %x id %7s", &f.seq, &f.group, &f.code, f.id);
  if (n == 4 && strlen(f.id) != 4) f.id[0] = 0;
  return n >= 3;
}

// "ok held seq D3-D5 group 2 code 11 id 2EA5 b12 F8  hold 3000 ms ..."  (our own hold is done:
// one counter per stage); hold_ms = the held time, 0 if the line has none
inline bool parse_held(const std::string &l, Frame &f, int &last_seq, int *hold_ms = nullptr) {
  f.id[0] = 0;
  int n = sscanf(l.c_str(), "ok held seq %x-%x group %d code %x id %7s", &f.seq, &last_seq, &f.group, &f.code, f.id);
  if (n == 5 && strlen(f.id) != 4) f.id[0] = 0;
  if (hold_ms) {
    *hold_ms = 0;
    const char *h = strstr(l.c_str(), " hold ");
    if (!h || sscanf(h, " hold %d ms", hold_ms) != 1) *hold_ms = 0;
  }
  return n >= 4;
}

inline int parse_id(const char *s) {          // "2EA5" -> 0x2EA5, -1 if not 4 hex digits
  if (!s || strlen(s) != 4) return -1;
  char *end;
  long v = strtol(s, &end, 16);
  return *end ? -1 : (int) v;
}

// 8-bit counter that wraps: is a newer than b?
inline bool seq_newer(int a, int b) {
  int d = (a - b) & 0xFF;
  return d > 0 && d < 128;
}

inline const char *code_name(int code) {
  static const char *names[32] = {
      "?",        "ON",           "DL",           "colder",       "lock",          "G2 ON",
      "G3 ON",    "G4 ON",        "G4 OFF",       "OFF",          "M OFF",         "night light",
      "G1 ON",    "timer 20 min", "timer 30 min", "timer 60 min", "10 %",          "brightness +",
      "warmer",   "timer 10 min", "G2 OFF",       "G3 OFF",       "20 %",          "CW",
      "brightness -", "G1 OFF",   "50 %",         "WW",           "ED (easy dim)", "75 %",
      "M ON",     "CDL"};
  return names[code & 0x1F];
}

inline const char *stage_name(int code) {
  return (code & 0xC0) == 0xC0 ? " (long hold)" : (code & 0x80) ? " (hold)" : "";
}

// Which group does a tap switch on/off? Returns 1-4, or 0 if none.
// Group buttons name their group; ON / OFF act on the group the remote has selected (byte 8;
// 0 = none selected yet, effect unknown -> no change). Held stages (code | 0x80/0xC0) don't count.
inline int group_effect(int code, int group, bool &on) {
  if (code & 0xC0) return 0;
  for (int g = 1; g <= 4; g++) {
    if (code == GROUP_ON[g]) { on = true; return g; }
    if (code == GROUP_OFF[g]) { on = false; return g; }
  }
  if (code == ON || code == OFF) {
    on = code == ON;
    return (group >= 1 && group <= 4) ? group : 0;
  }
  return 0;
}

// ---------------------------------------------------------------- lamp model
struct Params {
  int bri_steps = 15;      // brightness taps from the highest level down to the lowest (levels 0..15)
  int bri_min_pct = 1;     // the lowest level as shown in HA (it is below the 10 % preset)
  // preset positions on the 0..15 scale: 10 % is one tap above the lowest level (user, 2026-12-19);
  // 20/50/75 % assume the presets are linear between 10 % and 100 % (not counted yet)
  int bri_p10 = 1, bri_p20 = 3, bri_p50 = 7, bri_p75 = 11;
  int ct_steps = 20;       // colour steps from warmest (0) to coldest (ct_steps)
  int ct_cw = 5;           // CW preset position (~25 % towards cold)
  int ct_dl = 14;          // DL preset position (estimate: "bluer")
  // holding +/- or warmer/colder fades smoothly from the first moment; the whole range takes
  // (user, 2026-12-19) ~5 s for brightness and 5-6 s for colour
  int bri_full_ms = 5000;
  int ct_full_ms = 5500;
};

struct GroupState {        // plain data, stored across restarts
  uint8_t on;
  uint8_t bri;             // 0 .. bri_steps
  uint8_t ct;              // 0 (warmest) .. ct_steps (coldest)
};

struct Groups {            // index 1-4 = group 1-4 (0 unused)
  GroupState g[5];
};

inline Groups power_on_state(const Params &p) {
  Groups s;
  for (int i = 0; i < 5; i++) s.g[i] = {0, (uint8_t)p.bri_steps, 0};
  return s;
}

inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// sanity check of a configured model: presets strictly increasing inside the scale, so that
// step -> % -> step gives the same step again (the light entity relies on that)
inline bool params_ok(const Params &p) {
  return p.bri_steps >= 5 && p.bri_steps <= 100 && p.bri_min_pct >= 0 && p.bri_min_pct < 10 && 0 < p.bri_p10 &&
         p.bri_p10 < p.bri_p20 && p.bri_p20 < p.bri_p50 && p.bri_p50 < p.bri_p75 && p.bri_p75 < p.bri_steps &&
         p.ct_steps >= 2 && p.ct_steps <= 100 && p.ct_cw >= 0 && p.ct_cw <= p.ct_steps && p.ct_dl >= 0 &&
         p.ct_dl <= p.ct_steps && p.bri_full_ms >= 500 && p.ct_full_ms >= 500;
}

// step -> % shown in HA: piecewise linear through the presets, so a preset shows its own value
inline float bri_pct(const Params &p, int step) {
  const int st[6] = {0, p.bri_p10, p.bri_p20, p.bri_p50, p.bri_p75, p.bri_steps};
  const float pc[6] = {(float) p.bri_min_pct, 10, 20, 50, 75, 100};
  step = clampi(step, 0, p.bri_steps);
  for (int i = 1; i < 6; i++)
    if (step <= st[i]) return st[i] == st[i - 1] ? pc[i] : pc[i - 1] + (pc[i] - pc[i - 1]) * (step - st[i - 1]) / (st[i] - st[i - 1]);
  return 100;
}
// % -> nearest step
inline int bri_step(const Params &p, float pct) {
  int best = 0;
  for (int s = 1; s <= p.bri_steps; s++)
    if (fabsf(bri_pct(p, s) - pct) < fabsf(bri_pct(p, best) - pct)) best = s;
  return best;
}

struct Preset { int code; int step; };
inline int bri_presets(const Params &p, Preset out[4]) {
  out[0] = {B10, p.bri_p10};
  out[1] = {B20, p.bri_p20};
  out[2] = {B50, p.bri_p50};
  out[3] = {B75, p.bri_p75};
  return 4;
}

// steps a hold of `ms` fades (including the first one, which the hold's first stage already
// applied as a tap); 0 for buttons that don't fade
inline int hold_steps(const Params &p, int base, int ms) {
  int steps, full;
  if (base == PLUS || base == MINUS) steps = p.bri_steps, full = p.bri_full_ms;
  else if (base == WARMER || base == COLDER) steps = p.ct_steps, full = p.ct_full_ms;
  else return 0;
  int n = (int)((float) ms * steps / full + 0.5f);
  return n < 1 ? 1 : n;
}

// Applies one button press (code incl. hold flags) to the model. Returns the group whose
// state changed (1-4) or 0.
inline int apply(Groups &s, const Params &p, int code, int group) {
  bool on;
  int g = group_effect(code, group, on);
  if (g) {
    s.g[g].on = on;
    return g;
  }
  if (group < 1 || group > 4) return 0;          // no group selected: target unknown
  GroupState &st = s.g[group];
  int base = code & 0x3F;
  // held stages change nothing here: the fade is applied at the release, by its duration
  // (apply_hold_mask); the hold's first stage has no flags and counts as one tap
  if (code & 0xC0) return 0;
  const int n = 1;
  Preset pr[4];
  bri_presets(p, pr);
  switch (base) {
    case B10: st.bri = pr[0].step; break;
    case B20: st.bri = pr[1].step; break;
    case B50: st.bri = pr[2].step; break;
    case B75: st.bri = pr[3].step; break;
    case PLUS: st.bri = clampi(st.bri + n, 0, p.bri_steps); break;
    case MINUS: st.bri = clampi(st.bri - n, 0, p.bri_steps); break;
    case ED: st.bri = 0; break;
    case WW: st.ct = 0; break;
    case CW: st.ct = p.ct_cw; break;
    case DL: st.ct = p.ct_dl; break;
    case CDL: st.ct = p.ct_steps; break;
    case WARMER: st.ct = clampi(st.ct - n, 0, p.ct_steps); break;
    case COLDER: st.ct = clampi(st.ct + n, 0, p.ct_steps); break;
    default: return 0;
  }
  return group;
}

// ---------------------------------------------------------------- lamp slots
// A slot is one lamp (or lamp group): the remote it is paired with (ID + byte 12) and the group
// on that remote. Index 1-4 (0 unused). Learned from the lamp's own remote (learn mode).
constexpr int SLOTS = 4;
struct Slot {              // plain data, stored across restarts
  uint8_t used;
  uint8_t id[2];
  uint8_t b12;
  uint8_t group;           // 1-4
  uint8_t seq;             // last counter sent / heard for this remote
};
struct Slots {
  Slot s[SLOTS + 1];
};

inline uint16_t slot_id(const Slot &s) { return (uint16_t)(s.id[0] << 8 | s.id[1]); }

// slot of remote `id` and group `group`, 0 if none
inline int find_slot(const Slots &sl, uint16_t id, int group) {
  for (int i = 1; i <= SLOTS; i++)
    if (sl.s[i].used && slot_id(sl.s[i]) == id && sl.s[i].group == group) return i;
  return 0;
}

// next counter for remote `id` (one above the highest one of all slots with that remote); stored in all of them
inline uint8_t next_seq(Slots &sl, uint16_t id) {
  int best = -1;
  for (int i = 1; i <= SLOTS; i++)
    if (sl.s[i].used && slot_id(sl.s[i]) == id && (best < 0 || seq_newer(sl.s[i].seq, best))) best = sl.s[i].seq;
  uint8_t n = (uint8_t)((best < 0 ? 0 : best) + 1);
  for (int i = 1; i <= SLOTS; i++)
    if (sl.s[i].used && slot_id(sl.s[i]) == id) sl.s[i].seq = n;
  return n;
}

// a counter heard from remote `id` (keep the newest)
inline void heard_seq(Slots &sl, uint16_t id, int seq) {
  for (int i = 1; i <= SLOTS; i++)
    if (sl.s[i].used && slot_id(sl.s[i]) == id && seq_newer(seq, sl.s[i].seq)) sl.s[i].seq = seq;
}

// "force" = send absolute jump points even if the model thinks they aren't needed (resync)
struct Force { bool on = false, bri = false, ct = false; };

// Next button to press to bring `est` to `want` for group g, or 0 when there is nothing to do.
// Order: on/off, then brightness, then colour. Brightness: the cheaper of "+/- steps from the
// estimate" and "preset, then steps"; colour: steps or WW/CDL (the exact ends) as jump points.
inline int next_code(const GroupState &est, const GroupState &want, Force &f, const Params &p, int g) {
  if (g < 1 || g > 4) return 0;
  if (f.on || want.on != est.on) {
    f.on = false;
    return want.on ? GROUP_ON[g] : GROUP_OFF[g];
  }
  if (!want.on) {
    f.bri = f.ct = false;
    return 0;
  }
  if (f.bri || want.bri != est.bri) {
    Preset pr[4];
    bri_presets(p, pr);
    int best = 0;
    for (int i = 1; i < 4; i++)
      if (abs(want.bri - pr[i].step) < abs(want.bri - pr[best].step)) best = i;
    int viaPreset = 1 + abs(want.bri - pr[best].step);
    bool forced = f.bri;
    f.bri = false;
    // on a tie the preset wins: it also corrects a drifted estimate
    if (forced || viaPreset <= abs(want.bri - est.bri)) return pr[best].code;
    return want.bri > est.bri ? PLUS : MINUS;
  }
  if (f.ct || want.ct != est.ct) {
    int toWarm = 1 + want.ct, toCold = 1 + (p.ct_steps - want.ct);
    int steps = f.ct ? 1 << 20 : abs(want.ct - est.ct);
    f.ct = false;
    if (toWarm <= steps && toWarm <= toCold) return WW;     // tie: the jump point also resyncs
    if (toCold <= steps) return CDL;
    return want.ct > est.ct ? COLDER : WARMER;
  }
  return 0;
}

// ---------------------------------------------------------------- light entity values
// ESPHome colour-temperature light: brightness 0-1 (0 = off), colour 0 (cold) .. 1 (warm)
inline float light_brightness(const Params &p, const GroupState &s) { return bri_pct(p, s.bri) / 100.0f; }
inline float light_ct(const Params &p, const GroupState &s) { return 1.0f - (float)s.ct / p.ct_steps; }
inline int ct_step_from_light(const Params &p, float v) {
  return clampi((int)((1.0f - v) * p.ct_steps + 0.5f), 0, p.ct_steps);
}

// output values written by the light entity -> wanted state (brightness 0 = light off)
inline void want_brightness(const Params &p, GroupState &w, float v) {
  if (v <= 0.0005f) {
    w.on = 0;                      // keep the brightness for the next "on"
  } else {
    w.on = 1;
    w.bri = bri_step(p, v * 100.0f);
  }
}
inline void want_ct(const Params &p, GroupState &w, float v) { w.ct = ct_step_from_light(p, v); }

inline float mireds(float kelvin) { return 1e6f / kelvin; }
// colour entity value (0 cold .. 1 warm) -> mireds for LightCall::set_color_temperature
inline float light_mireds(const Params &p, const GroupState &s, float coldK, float warmK) {
  return mireds(coldK) + light_ct(p, s) * (mireds(warmK) - mireds(coldK));
}

inline bool same(const GroupState &a, const GroupState &b) {
  return a.on == b.on && (!a.on || (a.bri == b.bri && a.ct == b.ct));
}

using Wants = std::array<GroupState, 5>;
using Forces = std::array<Force, 5>;

// The bridge's state (one instance). Kept here and not in ESPHome globals because ESPHome
// declares its globals before it includes this file. Index 1-4 = slot (lamp), not group.
struct Bridge {
  Params params;
  Slots slots{};                           // learned remotes (the YAML saves them in flash)
  Groups est = power_on_state(Params{});   // estimated state per slot (the YAML saves it in flash)
  Wants want{};                            // what the light entities ask for
  Forces force{};                          // resync requests
};
inline Bridge bridge;

// A press of remote `id` (heard or sent by us): code (incl. hold flags), group = byte 8.
// Applies it to the slots it concerns; returns them as a bit mask (bit s = slot s, 1-4), 0 if none.
// Group 0 (no group selected on the remote yet) acts on all groups: the lamp follows such presses
// (seen 2026-12-19: brightness - with byte 8 = 00 dimmed lamp 1, group 2), so every slot of that
// remote gets them. Group buttons (G1-G4 ON/OFF) always name their own group.
inline int apply_press_mask(Bridge &b, uint16_t id, int code, int group) {
  bool on;
  int g = group_effect(code, group, on);
  if (g) {
    int s = find_slot(b.slots, id, g);
    if (s) b.est.g[s].on = on;
    return s ? 1 << s : 0;
  }
  bool all = group == 0;
  if (all && !(code & 0xC0) && (code == ON || code == OFF)) {   // ON / OFF, no group selected
    int mask = 0;
    for (int s = 1; s <= SLOTS; s++)
      if (b.slots.s[s].used && slot_id(b.slots.s[s]) == id) { b.est.g[s].on = code == ON; mask |= 1 << s; }
    return mask;
  }
  int mask = 0;
  for (int s = 1; s <= SLOTS; s++) {
    if (!b.slots.s[s].used || slot_id(b.slots.s[s]) != id) continue;
    if (!all && b.slots.s[s].group != group) continue;
    Groups tmp;
    tmp.g[1] = b.est.g[s];
    if (!apply(tmp, b.params, code, 1)) continue;
    b.est.g[s] = tmp.g[1];
    mask |= 1 << s;
  }
  return mask;
}

// The end of a hold of +/-/warmer/colder (code without flags) that lasted `ms`: adds the steps
// faded beyond the first one. Same slots as apply_press_mask. Returns the slots as a bit mask.
inline int apply_hold_mask(Bridge &b, uint16_t id, int code, int group, int ms) {
  int base = code & 0x3F;
  int n = hold_steps(b.params, base, ms) - 1;
  if (n <= 0 || group < 0 || group > 4) return 0;
  const Params &p = b.params;
  int mask = 0;
  for (int s = 1; s <= SLOTS; s++) {
    if (!b.slots.s[s].used || slot_id(b.slots.s[s]) != id) continue;
    if (group != 0 && b.slots.s[s].group != group) continue;
    GroupState &st = b.est.g[s];
    switch (base) {
      case PLUS: st.bri = clampi(st.bri + n, 0, p.bri_steps); break;
      case MINUS: st.bri = clampi(st.bri - n, 0, p.bri_steps); break;
      case WARMER: st.ct = clampi(st.ct - n, 0, p.ct_steps); break;
      case COLDER: st.ct = clampi(st.ct + n, 0, p.ct_steps); break;
    }
    mask |= 1 << s;
  }
  return mask;
}

// ---------------------------------------------------------------- counter after a reboot
// The counters are saved at most every 10 s and synced to flash after every burst of sends; after
// a power cut up to `offset` counters may have been lost, so every learned slot continues `offset`
// above its saved value (inside the 128 window that seq_newer() and the lamp would accept).
inline void apply_boot_offset(Slots &sl, int offset) {
  for (int i = 1; i <= SLOTS; i++)
    if (sl.s[i].used) sl.s[i].seq = (uint8_t)((sl.s[i].seq + offset) & 0xFF);
}

inline int lowest_slot(int mask) {
  for (int s = 1; s <= SLOTS; s++)
    if (mask & (1 << s)) return s;
  return 0;
}

// As apply_press_mask, but returns only the lowest slot (1-4) or 0.
inline int apply_press(Bridge &b, uint16_t id, int code, int group) {
  return lowest_slot(apply_press_mask(b, id, code, group));
}


// ---------------------------------------------------------------- link to the nRF52840 (UART)
// Protocol 2 (firmware/nrf52840-transmitter, "ver"): one line per press with the counter and a
// checksum, e.g. "send 14 2 5F29 F4 7B*3C" / "hold 11 2 1500 5F29 F4 7B*12"; answers "ok sent seq
// 7B ...", "ok held seq 7B-7C ...", "err busy seq 7B retry 12000 ms ...", "err ... seq 7B ...".
constexpr int TX_PROTO = 2;

// XOR of all characters (the nRF52840's txlimit::checksum)
inline uint8_t line_checksum(const char *s, size_t n) {
  uint8_t x = 0;
  for (size_t i = 0; i < n; i++) x ^= (uint8_t) s[i];
  return x;
}

// One transmit command (a tap, or a hold of ms) for lamp slot `slot`.
struct TxCmd {
  uint8_t slot = 0;
  uint8_t hold = 0;          // 0 = tap
  uint8_t planner = 0;       // sent by the planner (its answer only updates the estimate)
  int code = 0;
  int ms = 0;                // hold time
};

// "send CC G IIII BB SS*XX\n" / "hold CC G MS IIII BB SS*XX\n"; returns the length
inline int format_tx(char *buf, size_t n, const TxCmd &c, uint8_t seq, uint16_t rid, uint8_t b12, int group) {
  int k = c.hold ? snprintf(buf, n, "hold %02X %d %d %04X %02X %02X", c.code & 0x3F, group, c.ms, rid, b12, seq)
                 : snprintf(buf, n, "send %02X %d %04X %02X %02X", c.code & 0xFF, group, rid, b12, seq);
  if (k < 0 || (size_t) k + 5 > n) return 0;
  k += snprintf(buf + k, n - k, "*%02X\n", line_checksum(buf, k));
  return k;
}

// "ok ver fw 2.0.0 proto 2 ..." -> fw, proto
inline bool parse_ver(const std::string &l, std::string &fw, int &proto) {
  char v[24] = {0};
  if (sscanf(l.c_str(), "ok ver fw %23s proto %d", v, &proto) != 2) return false;
  fw = v;
  return true;
}

// " seq XX" in an "err ..." line (the nRF52840 adds it for the ESP32's commands); -1 if none
inline int parse_err_seq(const std::string &l) {
  if (l.rfind("err", 0) != 0) return -1;
  const char *p = strstr(l.c_str(), " seq ");
  unsigned v;
  char c;
  int k = p ? sscanf(p, " seq %2x%c", &v, &c) : 0;
  if (k < 1 || (k == 2 && c != ' ' && c != ':')) return -1;
  return (int) v;
}

// "err busy [seq XX] retry N ms" -> N (ms); false if not a busy line
inline bool parse_busy(const std::string &l, uint32_t &retry_ms) {
  if (l.rfind("err busy", 0) != 0) return false;
  const char *p = strstr(l.c_str(), " retry ");
  unsigned long v = 0;
  retry_ms = (p && sscanf(p, " retry %lu ms", &v) == 1) ? (uint32_t) v : 5000;
  return true;
}

// Air-time token bucket in front of the Home Assistant actions and buttons (not the planner):
// costs = expected air time (tap 0.75 s, hold ms + 0.6 s). Full: 30 s; refills 24 s per minute.
// Normal use (pressing buttons, even one every 2 s without end, an automation sending a few
// presses or holds) never empties it; an automation stuck in a loop is cut down to ~40 % air time
// instead of queueing endlessly. Refused presses are logged, never queued.
struct AirBucket {
  static constexpr int32_t CAP_MS = 30000;
  static constexpr int32_t REFILL_PER_S = 400;    // ms of air time per second
  int32_t level = CAP_MS;
  uint32_t last = 0;
  bool started = false;
  static int32_t cost(const TxCmd &c) { return c.hold ? c.ms + 600 : 750; }
  void refill(uint32_t now) {
    if (!started) { started = true; last = now; return; }
    uint32_t dt = now - last;
    if (dt < 4) return;
    int64_t add = (int64_t) dt * REFILL_PER_S / 1000;
    last += (uint32_t)(add * 1000 / REFILL_PER_S);
    level = (int32_t) (level + add > CAP_MS ? CAP_MS : level + add);
  }
  bool take(uint32_t now, const TxCmd &c) {
    refill(now);
    if (level < cost(c)) return false;
    level -= cost(c);
    return true;
  }
};

// The single transmit queue: every command (buttons, actions, planner) goes through it, one at a
// time. The next one is sent only after the answer to the previous one ("ok"/"err") or its timeout,
// and not before the previous one's air time + gap (tap 900 ms, hold ms + 900 ms after it was sent,
// as before). "err busy" keeps the command and retries it after the time the nRF52840 asks for.
struct TxQueue {
  static constexpr int CAP = 16;
  static constexpr uint32_t GAP_MS = 900, TIMEOUT_MS = 4000, RETRY_MIN_MS = 500, RETRY_MAX_MS = 60000;
  TxCmd q[CAP];
  int head = 0, n = 0;
  bool inflight = false;
  uint8_t seq = 0;           // counter of the command in flight
  uint16_t rid = 0;
  uint32_t sent_ms = 0, not_before = 0;
  int busy_count = 0;        // retries of the head after "err busy"

  enum Result { NONE, DONE, FAILED, BUSY, TIMEOUT };

  bool idle() const { return n == 0; }
  bool full() const { return n == CAP; }
  const TxCmd &front() const { return q[head]; }
  bool push(const TxCmd &c) {
    if (full()) return false;
    q[(head + n) % CAP] = c;
    n++;
    return true;
  }
  // the command to send now (or nullptr): queue not empty, nothing in flight, gap over
  const TxCmd *ready(uint32_t now) const {
    if (!n || inflight || (int32_t)(now - not_before) < 0) return nullptr;
    return &q[head];
  }
  uint32_t gap(const TxCmd &c) const { return c.hold ? (uint32_t) c.ms + GAP_MS : GAP_MS; }
  void sent(uint32_t now, uint8_t s, uint16_t r) {
    inflight = true;
    seq = s;
    rid = r;
    sent_ms = now;
  }
  void pop(TxCmd &done) {
    done = q[head];
    head = (head + 1) % CAP;
    n--;
    inflight = false;
    busy_count = 0;
  }
  // an answer line from the nRF52840; done = the finished command (DONE / FAILED)
  Result on_line(const std::string &l, uint32_t now, TxCmd &done) {
    if (!inflight) return NONE;
    Frame f;
    int last = 0;
    bool ok = parse_sent(l, f) || parse_held(l, f, last);
    if (ok) {
      int id = parse_id(f.id);
      if ((f.seq & 0xFF) != seq || (id >= 0 && id != rid)) return NONE;   // not ours (e.g. a USB console send)
      not_before = sent_ms + gap(q[head]);
      pop(done);
      return DONE;
    }
    int es = parse_err_seq(l);
    if (es < 0 || es != seq) return NONE;                                 // errors without our counter: logged only
    uint32_t retry;
    if (parse_busy(l, retry)) {
      inflight = false;
      busy_count++;
      if (retry < RETRY_MIN_MS) retry = RETRY_MIN_MS;
      if (retry > RETRY_MAX_MS) retry = RETRY_MAX_MS;
      not_before = now + retry;
      return BUSY;
    }
    not_before = now;
    pop(done);
    return FAILED;
  }
  // no answer in time: the command is given up (it may or may not have been sent)
  Result tick(uint32_t now, TxCmd &done) {
    if (!inflight) return NONE;
    uint32_t limit = gap(q[head]) - GAP_MS + TIMEOUT_MS;   // tap 4 s, hold ms + 4 s
    if (now - sent_ms < limit) return NONE;
    not_before = now;
    pop(done);
    return TIMEOUT;
  }
};

// the ESP32's link state (one instance each; ESPHome globals cannot hold these, see Bridge)
struct Link {
  int proto = -1;            // UART protocol of the nRF52840 ("ver"), -1 = not known yet
  bool dirty = false;        // counters changed since the last flash sync
  uint32_t last_sync = 0;
  bool sim_pending = false;  // "Simulate transmitter": answer due at sim_due
  uint32_t sim_due = 0;
  std::string sim_answer;
};
inline TxQueue txq;
inline AirBucket tx_bucket;
inline Link link;

}  // namespace lumaro
