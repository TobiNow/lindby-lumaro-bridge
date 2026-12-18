// nRF52840 RADIO driven directly (no SoftDevice): 1 Mbit GFSK (BLE 1M modulation, h = 0.5),
// no whitening, no CRC, fixed-length packets, any frequency 2400-2483 MHz.
#pragma once
#include <stdint.h>
#include "lumaro_frame.h"

namespace radio {

// One frame of a round: frequency and the chip stream sent there (frames differ per band).
struct Slot {
  uint16_t mhz;
  const uint8_t *chips;     // chipBytes bytes, MSB first; must stay valid during the burst
};

// Timing of a burst, measured with the CPU cycle counter (64 MHz), in microseconds.
//   ramp  = TXEN -> READY (radio ramp-up incl. the frequency change; fast ramp-up is used)
//   frame = TXEN -> DISABLED (ramp-up + air time + disable)
//   slot  = start of one frame -> start of the next (adds the CPU time between frames)
struct BurstStats {
  uint32_t frames;
  uint32_t rounds;
  uint32_t us;
  uint32_t rampMin, rampMax, rampSum;     // sums in us over all frames
  uint32_t frameMin, frameMax, frameSum;
  uint32_t slotMin, slotMax, slotSum;     // over frames - 1 gaps
};

bool validPower(int dbm);
void init(int8_t dbm);
void setPower(int8_t dbm);

// Sends one frame per slot in turn, back to back, until durationUs has passed; always finishes
// the current round. Each slot's chip stream: the first 4 bytes go out as the radio address, the
// rest as payload. Stops receiving first; call rxStart() again afterwards if wanted.
BurstStats burst(const Slot *slots, int n, int chipBytes, uint32_t durationUs);

// Receiving: syncs on the frame's SFD and stores the lumaro::RX_BYTES bytes after it.
void rxStart(uint16_t mhz);
void rxStop();
bool rxActive();
uint16_t rxFreq();
// true if a packet arrived since the last call; copies it and its RSSI (dBm)
bool rxPoll(uint8_t out[lumaro::RX_BYTES], int &rssiDbm);

}  // namespace radio
