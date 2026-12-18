// Frequency list, frequency -> band (checksum constant K) mapping and the per-burst plan.
// No hardware dependencies (also builds on a PC, see test/host_test.cpp).
//
// Why configurable: the 6 frequencies come in pairs 3 MHz apart that share one K. Either both are
// real carriers, or one of each pair is an image in the nRF24 receiver (not settled yet, see
// docs/research-log.md). So the list, the K of each entry and the subset actually used are all
// set at runtime ("freqs", "only").
#pragma once
#include <stdint.h>

namespace txplan {

constexpr int MAX_CHANS = 8;
constexpr uint16_t MHZ_MIN = 2400, MHZ_MAX = 2483;

struct Chan {
  uint16_t mhz;
  uint8_t k;       // checksum constant of byte 11 for frames sent on this frequency
  bool use;        // part of the transmit subset
};

// The measured list: 2404, 2407, 2442, 2445, 2472, 2475 with their band K, all used. Returns 6.
int defaultChans(Chan *out);

// "2404" (K from lumaro::defaultK) or "2404:56" (K in hex). use = true. false if malformed.
bool parseChan(const char *tok, Chan &c);

// Writes "2404:56" into buf (the subset flag is shown separately by the status line).
void formatChan(const Chan &c, char *buf, int len);

// Bursts send one frame per used frequency, in list order. Frames differ only by K, so one chip
// buffer per distinct K ("band") is built and each slot points to its band's buffer.
struct Plan {
  int nBands;
  uint8_t bandK[MAX_CHANS];
  int nSlots;
  uint16_t mhz[MAX_CHANS];
  uint8_t band[MAX_CHANS];     // index into bandK
};
void makePlan(const Chan *c, int n, Plan &p);

// Survey lists: "2404" or "2401-2411" appended to out (no duplicates). Returns the new count,
// or -1 if the token is malformed or the list would exceed max.
int addFreqSpec(const char *tok, uint16_t *out, int n, int max);

}  // namespace txplan
