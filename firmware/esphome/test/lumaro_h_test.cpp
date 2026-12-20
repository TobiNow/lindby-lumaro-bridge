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
  // ---- counter after a reboot: + offset (32), wraps, only learned slots
  {
    lumaro::Slots sl{};
    sl.s[1] = {1, {0x2E, 0xA5}, 0xF8, 2, 0xF0};
    sl.s[2] = {1, {0x5F, 0x29}, 0xF4, 2, 0x10};
    sl.s[3] = {0, {0, 0}, 0, 0, 0x55};
    lumaro::apply_boot_offset(sl, 32);
    CHECK(sl.s[1].seq == 0x10 && sl.s[2].seq == 0x30 && sl.s[3].seq == 0x55);
    CHECK(lumaro::seq_newer(sl.s[1].seq, 0xF0) && lumaro::seq_newer(sl.s[2].seq, 0x10));   // inside the window
  }
  // ---- nRF52840 link: line format with checksum, answers, ver
  {
    char buf[64];
    lumaro::TxCmd tap;
    tap.slot = 1; tap.code = 0x14;
    int k = lumaro::format_tx(buf, sizeof buf, tap, 0x7B, 0x5F29, 0xF4, 2);
    std::string l(buf, k);
    CHECK(l.rfind("send 14 2 5F29 F4 7B*", 0) == 0 && l.size() == 24 && l.back() == '\n');
    unsigned x = 0;
    CHECK(sscanf(l.c_str() + 21, "%2X", &x) == 1 && x == lumaro::line_checksum(buf, 20));
    lumaro::TxCmd hd;
    hd.slot = 1; hd.hold = 1; hd.code = 0x91; hd.ms = 1500;
    k = lumaro::format_tx(buf, sizeof buf, hd, 0x0C, 0x2EA5, 0xF8, 3);
    CHECK(std::string(buf, k).rfind("hold 11 3 1500 2EA5 F8 0C*", 0) == 0);
    CHECK(lumaro::format_tx(buf, 10, tap, 1, 2, 3, 4) == 0);                 // too small: nothing
    std::string fw;
    int proto = 0;
    CHECK(lumaro::parse_ver("ok ver fw 2.0.0 proto 2 power-cap 0 dBm air-cap 11000 ms", fw, proto) && fw == "2.0.0" &&
          proto == 2);
    CHECK(lumaro::parse_ver("ok ver fw 2.1.0 proto 2 power-cap 0 dBm air-cap 11000 ms budget 300000 ms per 600 s "
                            "softdevice ok fwupdate 1", fw, proto) && fw == "2.1.0" && proto == 2);   // transmitter 2.1.0
    CHECK(!lumaro::parse_ver("err unknown command 'ver' (help)", fw, proto));
    CHECK(lumaro::parse_err_seq("err busy seq 7B retry 12000 ms (air time ...)") == 0x7B);
    CHECK(lumaro::parse_err_seq("err checksum seq 0C: the form with SEQ needs the *XX checksum") == 0x0C);
    CHECK(lumaro::parse_err_seq("err group 0-4 seq 7B") == 0x7B);
    CHECK(lumaro::parse_err_seq("err checksum: wrong or malformed *XX, line ignored") == -1);
    CHECK(lumaro::parse_err_seq("ok sent seq 7B group 2") == -1);
    uint32_t rt = 0;
    CHECK(lumaro::parse_busy("err busy seq 7B retry 12000 ms (air time 295000 of 300000 ms per 600 s used)", rt) &&
          rt == 12000);
    CHECK(!lumaro::parse_busy("err airtime seq 10: 13060 ms planned", rt));
  }
  // ---- the transmit queue: one command at a time, ok / err / busy / timeout, nothing lost or merged
  {
    lumaro::TxQueue q;
    lumaro::TxCmd c, done;
    uint32_t t = 1000;
    // a hold and three taps pressed at once (e.g. "Brightness + (hold 2 s)" and buttons)
    lumaro::TxCmd h; h.slot = 1; h.hold = 1; h.code = 0x11; h.ms = 2000;
    CHECK(q.push(h));
    for (int i = 0; i < 3; i++) { c = lumaro::TxCmd(); c.slot = 1; c.code = 0x01 + i; CHECK(q.push(c)); }
    const lumaro::TxCmd *r = q.ready(t);
    CHECK(r && r->hold && r->ms == 2000);
    q.sent(t, 0x40, 0x2EA5);
    CHECK(!q.ready(t + 10));                                                  // one in flight
    CHECK(q.on_line("ok sent seq 3F group 2 code 05 id 2EA5", t + 100, done) == lumaro::TxQueue::NONE);  // not ours
    CHECK(q.on_line("ok held seq 40-41 group 2 code 11 id 5F29 b12 F4", t + 100, done) == lumaro::TxQueue::NONE);  // other id
    CHECK(q.on_line("err checksum: wrong or malformed *XX, line ignored", t + 100, done) == lumaro::TxQueue::NONE);
    CHECK(q.on_line("ok held seq 40-41 group 2 code 11 id 2EA5 b12 F8  hold 2000 ms", t + 2650, done) ==
          lumaro::TxQueue::DONE && done.hold && q.n == 3);
    CHECK(!q.ready(t + 2800));                                                // gap: hold ms + 900 after sending
    t += 2900;
    r = q.ready(t);
    CHECK(r && r->code == 0x01);
    q.sent(t, 0x42, 0x2EA5);
    // busy: kept, retried after the time asked for, same command
    CHECK(q.on_line("err busy seq 42 retry 12000 ms (air time ...)", t + 5, done) == lumaro::TxQueue::BUSY && q.n == 3);
    CHECK(!q.ready(t + 11000) && q.ready(t + 12010) && q.ready(t + 12010)->code == 0x01);
    t += 12010;
    q.sent(t, 0x43, 0x2EA5);
    CHECK(q.on_line("ok sent seq 43 group 2 code 01 id 2EA5 b12 F8", t + 760, done) == lumaro::TxQueue::DONE &&
          done.code == 0x01);
    CHECK(!q.ready(t + 800) && q.ready(t + 900) && q.ready(t + 900)->code == 0x02);
    t += 900;
    q.sent(t, 0x44, 0x2EA5);
    CHECK(q.on_line("err radio timeout seq 44: stopped after 3 frames, radio reset", t + 50, done) ==
          lumaro::TxQueue::FAILED && done.code == 0x02);                     // other errors: given up, logged
    CHECK(q.ready(t + 51) && q.ready(t + 51)->code == 0x03);
    t += 51;
    q.sent(t, 0x45, 0x2EA5);
    CHECK(q.tick(t + 3999, done) == lumaro::TxQueue::NONE);
    CHECK(q.tick(t + 4000, done) == lumaro::TxQueue::TIMEOUT && done.code == 0x03 && q.idle());
    // full queue refuses (the caller logs it), nothing overwritten
    for (int i = 0; i < lumaro::TxQueue::CAP; i++) { c.code = i; CHECK(q.push(c)); }
    CHECK(!q.push(c) && q.front().code == 0);
    // a long busy stretch: every command still goes out, in order (seen from the nRF side)
    lumaro::TxQueue q2;
    int sentCodes[40], ns = 0, busyAnswers = 0;
    for (int i = 0; i < 12; i++) { c = lumaro::TxCmd(); c.code = 0x10 + i; q2.push(c); }
    t = 100000;
    uint8_t sq = 0;
    for (int step = 0; step < 100000 && !q2.idle(); step++, t += 20) {
      if (const lumaro::TxCmd *x = q2.ready(t)) { q2.sent(t, ++sq, 0x2EA5); (void) x; }
      if (!q2.inflight) continue;
      char line[80];
      if (busyAnswers < 5 && q2.front().code == 0x14) {                    // the nRF refuses 5 times
        snprintf(line, sizeof line, "err busy seq %02X retry 3000 ms", sq);
        busyAnswers++;
      } else {
        snprintf(line, sizeof line, "ok sent seq %02X group 2 code %02X id 2EA5", sq, q2.front().code);
      }
      if (q2.on_line(line, t + 1, done) == lumaro::TxQueue::DONE) sentCodes[ns++] = done.code;
    }
    CHECK(ns == 12 && busyAnswers == 5);
    for (int i = 0; i < ns; i++) CHECK(sentCodes[i] == 0x10 + i);
  }
  // ---- token bucket in front of the actions and buttons
  {
    lumaro::AirBucket b;
    lumaro::TxCmd tap, hold10;
    hold10.hold = 1; hold10.ms = 10000;
    uint32_t t = 5000;
    int n = 0;
    while (b.take(t, tap)) n++;                                              // 30 s / 0.75 s
    CHECK(n == 40);
    t += 1900;                                                               // 1.9 s -> 0.76 s refilled
    CHECK(b.take(t, tap) && !b.take(t, tap));
    lumaro::AirBucket b2;
    CHECK(b2.take(0, hold10) && b2.take(0, hold10) && !b2.take(0, hold10));  // 2 x 10.6 s, not a third
    CHECK(b2.take(60000, hold10));                                           // a minute later: 24 s back
    // normal use: a button every 2 s for 10 minutes never runs dry
    lumaro::AirBucket b3;
    bool ok = true;
    for (uint32_t tt = 0; tt < 600000; tt += 2000) ok &= b3.take(tt, tap);
    CHECK(ok);
    // one-shot: 10 hold actions (2 s each) in a row from an automation
    lumaro::AirBucket b4;
    lumaro::TxCmd h2; h2.hold = 1; h2.ms = 2000;
    ok = true;
    for (int i = 0; i < 10; i++) ok &= b4.take(i * 2900, h2);
    CHECK(ok);
  }
  printf("lumaro.h test: %s\n", bad ? "FAIL" : "all OK");
  return bad ? 1 : 0;
}
