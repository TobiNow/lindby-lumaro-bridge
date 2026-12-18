// nRF52840 RADIO driven directly (no SoftDevice): 1 Mbit GFSK (BLE 1M modulation, h = 0.5),
// no whitening, no CRC, fixed-length packets, any frequency 2400-2483 MHz.
#pragma once
#include <stdint.h>
#include "lumaro_frame.h"

namespace radio {

struct BurstStats {
  uint32_t frames;
  uint32_t rounds;
  uint32_t us;
};

bool validPower(int dbm);
void init(int8_t dbm);
void setPower(int8_t dbm);

// Sends a chip stream (lumaro::CHIP_BYTES bytes, MSB first) on each frequency in turn,
// back to back, until durationUs has passed; always finishes the current round.
// Stops receiving first; call rxStart() again afterwards if wanted.
BurstStats burst(const uint8_t *chips, const uint16_t *mhz, int n, uint32_t durationUs);

// Receiving: syncs on the frame's SFD and stores the lumaro::RX_BYTES bytes after it.
void rxStart(uint16_t mhz);
void rxStop();
bool rxActive();
// true if a packet arrived since the last call; copies it and its RSSI (dBm)
bool rxPoll(uint8_t out[lumaro::RX_BYTES], int &rssiDbm);

}  // namespace radio
