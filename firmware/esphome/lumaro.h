// Helpers for lumaro-bridge.yaml (no ESPHome ids here, so everything can be tested on a PC):
//  - parse the nRF52840's answer lines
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

// "rx id 2EA5 seq 79 group 2 code 05 b10 05 b12 F8 rssi -61"  (heard from an original remote)
inline bool parse_rx(const std::string &l, Frame &f) {
  return sscanf(l.c_str(), "rx id %7s seq %x group %d code %x b10 %x b12 %*x rssi %d", f.id, &f.seq,
                &f.group, &f.code, &f.b10, &f.rssi) == 6;
}

// "ok sent seq 7A group 2 code 14 ..."  (our own transmission is done)
inline bool parse_sent(const std::string &l, Frame &f) {
  return sscanf(l.c_str(), "ok sent seq %x group %d code %x", &f.seq, &f.group, &f.code) == 3;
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
  int bri_steps = 15;      // brightness steps from the lowest to the highest level
  int bri_min_pct = 10;    // lowest level in % (the 10 % preset)
  int ct_steps = 20;       // colour steps from warmest (0) to coldest (ct_steps)
  int ct_cw = 5;           // CW preset position (~25 % towards cold)
  int ct_dl = 14;          // DL preset position (estimate: "bluer")
  int hold_steps = 3;      // steps assumed per hold stage of +/-/warmer/colder (estimate)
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

inline float bri_pct(const Params &p, int step) {
  return p.bri_min_pct + step * (100.0f - p.bri_min_pct) / p.bri_steps;
}
inline int bri_step(const Params &p, float pct) {
  float s = (pct - p.bri_min_pct) * p.bri_steps / (100.0f - p.bri_min_pct);
  return clampi((int)(s + (s >= 0 ? 0.5f : -0.5f)), 0, p.bri_steps);
}

struct Preset { int code; int step; };
inline int bri_presets(const Params &p, Preset out[4]) {
  const int codes[4] = {B10, B20, B50, B75}, pcts[4] = {10, 20, 50, 75};
  for (int i = 0; i < 4; i++) out[i] = {codes[i], bri_step(p, pcts[i])};
  return 4;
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
  bool held = code & 0xC0;
  int n = held ? p.hold_steps : 1;
  if (held && base != PLUS && base != MINUS && base != WARMER && base != COLDER) return 0;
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
// declares its globals before it includes this file.
struct Bridge {
  Params params;
  Groups est = power_on_state(Params{});   // estimated lamp state (the YAML saves it in flash)
  Wants want{};                            // what the light entities ask for
  Forces force{};                          // resync requests
};
inline Bridge bridge;

}  // namespace lumaro
