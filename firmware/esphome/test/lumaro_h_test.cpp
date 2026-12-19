// PC test for lumaro.h: lines exactly as the nRF52840 firmware prints them (same printf formats).
#include <cstdio>
#include <string>
#include "../lumaro.h"

static int bad = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)

static std::string fmt_rx(int id0, int id1, int seq, int g, int code, int b10, int b12, int rssi,
                          int k = 0x56, int mhz = 2404) {
  char b[128];  // format copied from firmware/nrf52840-transmitter/src/main.cpp
  snprintf(b, sizeof b, "rx id %02X%02X seq %02X group %u code %02X b10 %02X b12 %02X rssi %d k %02X mhz %u",
           id0, id1, seq, g, code, b10, b12, rssi, k, mhz);
  return b;
}

int main() {
  lumaro::Frame f;
  bool on = false;
  CHECK(lumaro::parse_rx(fmt_rx(0x2E, 0xA5, 0x79, 2, 0x05, 0x05, 0xF8, -61), f));
  CHECK(std::string(f.id) == "2EA5" && f.seq == 0x79 && f.group == 2 && f.code == 0x05);
  CHECK(lumaro::group_effect(f.code, f.group, on) == 2 && on);
  CHECK(lumaro::parse_rx(fmt_rx(0x5F, 0x29, 0xE9, 0, 0xC1, 0x01, 0xF4, -80), f));
  CHECK(std::string(f.id) == "5F29" && f.code == 0xC1);
  CHECK(lumaro::group_effect(f.code, f.group, on) == 0);              // held stage: no change
  // older firmware without "k ... mhz ..." at the end still parses
  CHECK(lumaro::parse_rx("rx id 2EA5 seq 7B group 1 code 0C b10 0C b12 F8 rssi -55", f));
  CHECK(f.seq == 0x7B && f.group == 1 && f.code == 0x0C);
  CHECK(lumaro::parse_rx("rx id 5F29 seq E0 group 2 code 1A", f));      // short form (simulation text)
  CHECK(std::string(f.id) == "5F29" && f.seq == 0xE0 && f.code == 0x1A);
  CHECK(lumaro::parse_rx(fmt_rx(0x2E, 0xA5, 0x60, 0, 0xC1, 0x01, 0xF8, -47, 0x9A, 2475), f));
  CHECK(f.seq == 0x60 && f.code == 0xC1);
  // current firmware: id and byte 12 after the code; "ok held" for holds
  CHECK(lumaro::parse_sent("ok sent seq D3 group 2 code 14 id 5F29 b12 F4  A 17 rounds 102 frames 146 ms  "
                           "B 70 rounds 420 frames 602 ms  round 8600 us  6 freqs 3 bands", f));
  CHECK(f.seq == 0xD3 && f.group == 2 && f.code == 0x14 && std::string(f.id) == "5F29");
  int last = 0;
  CHECK(lumaro::parse_held("ok held seq D3-D5 group 2 code 11 id 2EA5 b12 F8  hold 3000 ms  A 300 frames", f, last));
  CHECK(f.seq == 0xD3 && last == 0xD5 && f.group == 2 && f.code == 0x11 && std::string(f.id) == "2EA5");
  CHECK(!lumaro::parse_held("ok sent seq D3 group 2 code 14", f, last));
  {
    int hms = -1;
    CHECK(lumaro::parse_held("ok held seq D3-D5 group 2 code 11 id 2EA5 b12 F8  hold 3000 ms  A 300 frames", f, last, &hms) &&
          hms == 3000);
    CHECK(lumaro::parse_held("ok held seq D3-D5 group 2 code 11", f, last, &hms) && hms == 0);
  }
  // brightness scale: lowest level below the 10 % preset; presets show their own value
  {
    lumaro::Params Q;
    CHECK(lumaro::bri_pct(Q, 0) == Q.bri_min_pct && lumaro::bri_pct(Q, Q.bri_p10) == 10.0f &&
          lumaro::bri_pct(Q, Q.bri_p50) == 50.0f && lumaro::bri_pct(Q, Q.bri_steps) == 100.0f);
    CHECK(lumaro::bri_step(Q, 1) == 0 && lumaro::bri_step(Q, 10) == Q.bri_p10 && lumaro::bri_step(Q, 75) == Q.bri_p75 &&
          lumaro::bri_step(Q, 100) == Q.bri_steps);
    for (int s = 1; s <= Q.bri_steps; s++) CHECK(lumaro::bri_pct(Q, s) > lumaro::bri_pct(Q, s - 1));
    // light entity round trip (step -> HA value -> step) for every step: otherwise the box would
    // "correct" every remote press (seen 2026-12-19 with scrambled settings)
    for (int s = 0; s <= Q.bri_steps; s++) {
      lumaro::GroupState g = {1, (uint8_t) s, 0}, w = g;
      lumaro::want_brightness(Q, w, lumaro::light_brightness(Q, g));
      CHECK(w.on && w.bri == s);
    }
    CHECK(lumaro::params_ok(Q));
    lumaro::Params old6;                 // the old positional list {15, 10, 20, 5, 14, 3} on the new layout
    old6.bri_steps = 15; old6.bri_min_pct = 10; old6.bri_p10 = 20; old6.bri_p20 = 5; old6.bri_p50 = 14; old6.bri_p75 = 3;
    CHECK(!lumaro::params_ok(old6));
    // holds by time: whole range in bri_full_ms / ct_full_ms
    CHECK(lumaro::hold_steps(Q, 0x18, Q.bri_full_ms) == Q.bri_steps && lumaro::hold_steps(Q, 0x11, 100) == 1);
    CHECK(lumaro::hold_steps(Q, 0x12, Q.ct_full_ms) == Q.ct_steps && lumaro::hold_steps(Q, 0x1A, 2000) == 0);
  }
  CHECK(lumaro::parse_id("2EA5") == 0x2EA5 && lumaro::parse_id("2EA") == -1 && lumaro::parse_id("XYZW") == -1);
  CHECK(lumaro::parse_sent("ok sent seq 7A group 2 code 14  A 17 rounds 102 frames 141 ms  B 70 rounds", f));
  CHECK(lumaro::parse_sent("ok sent seq 7B group 2 code 05  A 16 rounds 96 frames 142 ms  B 69 rounds 414 "
                           "frames 600 ms  round 8701 us  6 freqs 3 bands  timing us min/avg/max:  A ramp "
                           "40/40/41 frame 1431/1431/1432 slot 1436/1450/1460", f));
  CHECK(f.seq == 0x7B && f.code == 0x05);
  CHECK(lumaro::parse_sent("ok sent seq 7A group 2 code 14  A 17 rounds 102 frames 141 ms  B 70 rounds", f));
  CHECK(f.seq == 0x7A && f.group == 2 && f.code == 0x14);
  CHECK(lumaro::group_effect(f.code, f.group, on) == 2 && !on);
  CHECK(lumaro::group_effect(0x01, 3, on) == 3 && on);                // ON acts on the selected group
  CHECK(lumaro::group_effect(0x09, 0, on) == 0);                      // no group selected: unknown
  CHECK(lumaro::group_effect(0x11, 2, on) == 0);                      // brightness: no on/off change
  CHECK(!lumaro::parse_rx("ok status id 2EA5 b12 F8 seq 00", f));
  CHECK(!lumaro::parse_sent("ok seq 7B", f));
  CHECK(!lumaro::parse_sent("err unknown command 'x' (help)", f));
  CHECK(lumaro::seq_newer(0x01, 0xFF) && !lumaro::seq_newer(0xFF, 0x01) && !lumaro::seq_newer(5, 5));
  CHECK(std::string(lumaro::code_name(0x14)) == "G2 OFF" && std::string(lumaro::code_name(0x1F)) == "CDL");
  // ---- lamp model + planner: from every state to every target, simulated taps
  lumaro::Params P;
  int worst = 0, runs = 0;
  long total = 0;
  for (int force = 0; force < 2; force++)
    for (int eon = 0; eon < 2; eon++)
      for (int won = 0; won < 2; won++)
        for (int eb = 0; eb <= P.bri_steps; eb++)
          for (int wb = 0; wb <= P.bri_steps; wb++)
            for (int ec = 0; ec <= P.ct_steps; ec += (force ? 4 : 1))
              for (int wc = 0; wc <= P.ct_steps; wc++) {
                lumaro::Groups s = lumaro::power_on_state(P);
                s.g[2] = {(uint8_t)eon, (uint8_t)eb, (uint8_t)ec};
                lumaro::GroupState want = {(uint8_t)won, (uint8_t)wb, (uint8_t)wc};
                lumaro::Force f;
                f.on = f.bri = f.ct = force;
                int n = 0, code;
                while ((code = lumaro::next_code(s.g[2], want, f, P, 2)) && n < 60) {
                  lumaro::apply(s, P, code, 2);
                  n++;
                }
                bool ok = s.g[2].on == want.on && (!want.on || (s.g[2].bri == want.bri && s.g[2].ct == want.ct));
                if (!ok || n >= 60) {
                  if (bad < 10) printf("FAIL planner force %d est %d/%d/%d want %d/%d/%d -> %d/%d/%d after %d\n",
                                       force, eon, eb, ec, won, wb, wc, s.g[2].on, s.g[2].bri, s.g[2].ct, n);
                  bad++;
                }
                if (s.g[1].on || s.g[1].bri != P.bri_steps || s.g[3].on) bad++;   // other groups untouched
                worst = n > worst ? n : worst;
                total += n;
                runs++;
              }
  printf("planner: %d cases, avg %.1f taps, worst %d taps\n", runs, (double)total / runs, worst);

  // light entity values round trip exactly to model steps
  for (int b = 0; b <= P.bri_steps; b++) {
    lumaro::GroupState g = {1, (uint8_t)b, 0};
    CHECK(lumaro::bri_step(P, lumaro::light_brightness(P, g) * 100.0f) == b);
  }
  for (int c = 0; c <= P.ct_steps; c++) {
    lumaro::GroupState g = {1, 0, (uint8_t)c};
    CHECK(lumaro::ct_step_from_light(P, lumaro::light_ct(P, g)) == c);
  }
  // the original remote's presses update the model
  {
    lumaro::Groups s = lumaro::power_on_state(P);
    CHECK(lumaro::apply(s, P, 0x05, 0) == 2 && s.g[2].on);            // G2 ON
    CHECK(lumaro::apply(s, P, 0x1A, 2) == 2 && s.g[2].bri == lumaro::bri_step(P, 50));
    CHECK(lumaro::apply(s, P, 0x11, 2) == 2 && s.g[2].bri == lumaro::bri_step(P, 50) + 1);
    CHECK(lumaro::apply(s, P, 0x91, 2) == 0 && s.g[2].bri == lumaro::bri_step(P, 50) + 1);   // held stage: at release
    CHECK(lumaro::apply(s, P, 0x1F, 2) == 2 && s.g[2].ct == P.ct_steps);  // CDL
    CHECK(lumaro::apply(s, P, 0x12, 2) == 2 && s.g[2].ct == P.ct_steps - 1);
    CHECK(lumaro::apply(s, P, 0x1C, 2) == 2 && s.g[2].bri == 0);         // ED
    CHECK(lumaro::apply(s, P, 0x11, 0) == 0);                             // no group: unknown
    CHECK(lumaro::apply(s, P, 0x04, 2) == 0 && lumaro::apply(s, P, 0x13, 2) == 0);  // lock, timer
    CHECK(lumaro::apply(s, P, 0x09, 2) == 2 && !s.g[2].on);
    CHECK(s.g[1].on == 0 && s.g[3].on == 0);
  }
  // lamp slots: presses of a remote reach only the slot of that remote and group
  {
    lumaro::Bridge b;
    b.params = P;
    b.est = lumaro::power_on_state(P);
    b.slots.s[1] = {1, {0x2E, 0xA5}, 0xF8, 2, 0xD2};     // lamp 1: remote 1, group 2
    b.slots.s[2] = {1, {0x5F, 0x29}, 0xF4, 2, 0x10};     // lamp 2: remote 2, group 2
    b.slots.s[3] = {1, {0x2E, 0xA5}, 0xF8, 3, 0xD0};     // lamp 3: remote 1, group 3 (older counter)
    CHECK(lumaro::find_slot(b.slots, 0x5F29, 2) == 2 && lumaro::find_slot(b.slots, 0x5F29, 1) == 0);
    CHECK(lumaro::apply_press(b, 0x5F29, 0x05, 0) == 2 && b.est.g[2].on && !b.est.g[1].on);   // remote 2: G2 ON
    CHECK(lumaro::apply_press(b, 0x2EA5, 0x06, 0) == 3 && b.est.g[3].on && !b.est.g[1].on);   // remote 1: G3 ON
    CHECK(lumaro::apply_press(b, 0x2EA5, 0x01, 2) == 1 && b.est.g[1].on);                      // ON, group 2 selected
    CHECK(lumaro::apply_press(b, 0x2EA5, 0x1A, 3) == 3 && b.est.g[3].bri == lumaro::bri_step(P, 50));
    CHECK(b.est.g[1].bri == P.bri_steps);                                                       // lamp 1 untouched
    CHECK(lumaro::apply_press(b, 0x1234, 0x05, 0) == 0);                                        // unknown remote
    CHECK(lumaro::apply_press(b, 0x2EA5, 0x07, 0) == 0);                                        // G4: no slot
    // group 0 (nothing selected on the remote): every slot of that remote, no other remote
    b.est.g[1].bri = b.est.g[3].bri = P.bri_steps;
    CHECK(lumaro::apply_press_mask(b, 0x2EA5, 0x18, 0) == ((1 << 1) | (1 << 3)));               // brightness -
    CHECK(b.est.g[1].bri == P.bri_steps - 1 && b.est.g[3].bri == P.bri_steps - 1);
    CHECK(b.est.g[2].bri == P.bri_steps);                                                       // remote 2's lamp untouched
    CHECK(lumaro::apply_press_mask(b, 0x2EA5, 0x1D, 0) == ((1 << 1) | (1 << 3)));               // 75 %
    CHECK(b.est.g[1].bri == lumaro::bri_step(P, 75) && b.est.g[3].bri == lumaro::bri_step(P, 75));
    CHECK(lumaro::apply_press_mask(b, 0x2EA5, 0x09, 0) == ((1 << 1) | (1 << 3)));               // OFF, no group
    CHECK(!b.est.g[1].on && !b.est.g[3].on && b.est.g[2].on);
    CHECK(lumaro::apply_press(b, 0x2EA5, 0x01, 0) == 1 && b.est.g[1].on && b.est.g[3].on);      // ON, no group
    CHECK(lumaro::apply_press_mask(b, 0x2EA5, 0x18, 2) == (1 << 1));                            // group 2: lamp 1 only
    CHECK(lumaro::apply_press_mask(b, 0x2EA5, 0x18, 4) == 0);                                   // group 4: no slot
    // hold end: steps by time, beyond the first (tap) step; group 0 = all slots of that remote
    b.est.g[1].bri = b.est.g[3].bri = P.bri_steps;
    CHECK(lumaro::apply_hold_mask(b, 0x2EA5, 0x18, 0, P.bri_full_ms * 2 / 3) == ((1 << 1) | (1 << 3)));
    CHECK(b.est.g[1].bri == P.bri_steps - (P.bri_steps * 2 / 3 - 1) && b.est.g[3].bri == b.est.g[1].bri);
    CHECK(lumaro::apply_hold_mask(b, 0x2EA5, 0x18, 2, 20000) == (1 << 1) && b.est.g[1].bri == 0);   // clamps
    CHECK(lumaro::apply_hold_mask(b, 0x2EA5, 0x18, 2, 200) == 0);                                // short: only the tap
    b.est.g[1].ct = 0;
    CHECK(lumaro::apply_hold_mask(b, 0x2EA5, 0x13, 2, 0) == 0);                                  // not a fading button
    // counters per remote: one above the highest of all slots with that remote
    CHECK(lumaro::next_seq(b.slots, 0x2EA5) == 0xD3 && b.slots.s[3].seq == 0xD3 && b.slots.s[1].seq == 0xD3);
    CHECK(lumaro::next_seq(b.slots, 0x5F29) == 0x11);
    lumaro::heard_seq(b.slots, 0x2EA5, 0xF0);
    CHECK(b.slots.s[1].seq == 0xF0 && b.slots.s[3].seq == 0xF0 && b.slots.s[2].seq == 0x11);
    lumaro::heard_seq(b.slots, 0x2EA5, 0xE0);                                                   // older (8-bit wrap): ignored
    CHECK(b.slots.s[1].seq == 0xF0);
    // the planner for a slot uses that slot's group
    lumaro::GroupState want = {1, (uint8_t)P.bri_steps, 0};
    lumaro::Force fo;
    CHECK(lumaro::next_code(b.est.g[2], want, fo, P, b.slots.s[2].group) == 0);                // already on
    want.on = 0;
    CHECK(lumaro::next_code(b.est.g[2], want, fo, P, b.slots.s[2].group) == 0x14);             // G2 OFF
  }
  printf("lumaro.h test: %s\n", bad ? "FAIL" : "all OK");
  return bad ? 1 : 0;
}
