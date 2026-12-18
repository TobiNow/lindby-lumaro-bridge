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
  CHECK(std::string(f.id) == "2EA5" && f.seq == 0x79 && f.group == 2 && f.code == 0x05 && f.rssi == -61);
  CHECK(lumaro::group_effect(f.code, f.group, on) == 2 && on);
  CHECK(lumaro::parse_rx(fmt_rx(0x5F, 0x29, 0xE9, 0, 0xC1, 0x01, 0xF4, -80), f));
  CHECK(std::string(f.id) == "5F29" && f.code == 0xC1);
  CHECK(lumaro::group_effect(f.code, f.group, on) == 0);              // held stage: no change
  // older firmware without "k ... mhz ..." at the end still parses
  CHECK(lumaro::parse_rx("rx id 2EA5 seq 7B group 1 code 0C b10 0C b12 F8 rssi -55", f));
  CHECK(f.seq == 0x7B && f.group == 1 && f.code == 0x0C && f.rssi == -55);
  CHECK(lumaro::parse_rx(fmt_rx(0x2E, 0xA5, 0x60, 0, 0xC1, 0x01, 0xF8, -47, 0x9A, 2475), f));
  CHECK(f.seq == 0x60 && f.code == 0xC1 && f.rssi == -47);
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
    CHECK(lumaro::apply(s, P, 0x91, 2) == 2 && s.g[2].bri == lumaro::bri_step(P, 50) + 1 + P.hold_steps);
    CHECK(lumaro::apply(s, P, 0x1F, 2) == 2 && s.g[2].ct == P.ct_steps);  // CDL
    CHECK(lumaro::apply(s, P, 0x12, 2) == 2 && s.g[2].ct == P.ct_steps - 1);
    CHECK(lumaro::apply(s, P, 0x1C, 2) == 2 && s.g[2].bri == 0);         // ED
    CHECK(lumaro::apply(s, P, 0x11, 0) == 0);                             // no group: unknown
    CHECK(lumaro::apply(s, P, 0x04, 2) == 0 && lumaro::apply(s, P, 0x13, 2) == 0);  // lock, timer
    CHECK(lumaro::apply(s, P, 0x09, 2) == 2 && !s.g[2].on);
    CHECK(s.g[1].on == 0 && s.g[3].on == 0);
  }
  printf("lumaro.h test: %s\n", bad ? "FAIL" : "all OK");
  return bad ? 1 : 0;
}
