// nRF52840 RADIO driven directly (no SoftDevice): 1 Mbit GFSK (BLE 1M modulation, h = 0.5),
// no whitening, no CRC, fixed-length packets, receive on 2400-2483 MHz; transmit
// frequencies are limited to 2402-2480 MHz by txplan (TX_MHZ_MIN/MAX).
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
  bool fault;                             // a radio event timed out: burst stopped, radio reset
};

// TX power: only the chip's steps up to txlimit::TX_POWER_CAP_DBM are valid; setPower() turns
// anything else into the cap.
bool validPower(int dbm);
bool init(int8_t dbm);                     // false if the crystal or the radio did not respond
void setPower(int8_t dbm);
int8_t power();                            // the power actually set
uint32_t faultCount();                     // radio timeouts (each one: radio power-cycled)

// Sends one frame per slot in turn, back to back, until durationUs has passed; always finishes
// the current round. Feeds the watchdog after every round. On a radio timeout it stops at once
// (fault = true). Each slot's chip stream: the first 4 bytes go out as the radio address, the
// rest as payload. Stops receiving first; call rxStart() again afterwards if wanted.
BurstStats burst(const Slot *slots, int n, int chipBytes, uint32_t durationUs);

// Receiving: syncs on a 40-chip pattern (normally the frame's SFD) and stores the bytes after it.
constexpr int RX_MAX_BYTES = 168;          // bytes stored after the sync (frame after the SFD: 131)
struct RxConfig {
  bool nrfMode;      // false: Ble_1Mbit (h = 0.5, normal), true: Nrf_1Mbit (nRF24-compatible receiver)
  uint8_t order;     // diagnostics: 0 = documented bit order; 1 = each sync byte bit-reversed,
                     //              2 = sync bytes in reverse order, 3 = both
  uint8_t sync[5];   // the 40 sync chips in time order, MSB first
  int len;           // bytes to store after the sync (1..RX_MAX_BYTES)
  uint8_t syncLen;   // sync bytes used, 2..5 (diagnostics: short syncs also trigger on noise)
};
void rxConfigure(const RxConfig &c);       // applied at the next rxStart()
void rxStart(uint16_t mhz);
void rxStop();
bool rxActive();
uint16_t rxFreq();
// true if a packet arrived since the last call; copies its len bytes and its RSSI (dBm)
bool rxPoll(uint8_t out[RX_MAX_BYTES], int &rssiDbm);

// ---- receive-path diagnostics (both stop receiving; call rxStart() again afterwards) ----
// Signal level: one pass over the frequencies, dwellUs each (RX state, RSSI sampled continuously,
// independent of any sync pattern). Per frequency: max dBm, sum and count of samples, samples >= hotDbm.
struct RssiStat { uint16_t mhz; int maxDbm; int32_t sum; uint32_t n; uint32_t hot; };
bool rssiPass(RssiStat *st, int n, uint32_t dwellUs, int hotDbm);   // false: radio timeout

// Energy bursts on one frequency: RSSI sampled back to back for ms milliseconds; a burst starts at a
// sample >= thrDbm and ends 30 us after the last such sample. Times from the CPU cycle counter.
struct Burst { uint32_t startUs; uint16_t lenUs; int8_t maxDbm; };
constexpr int MAX_BURSTS = 3000;
int burstLog(uint16_t mhz, uint32_t ms, int thrDbm, Burst *out, int maxN, uint32_t &samples);  // -1: radio timeout

// Standard BLE advertising receiver (access address 8E89BED6, 24-bit CRC, whitening) on channel
// 37/38/39 for ms milliseconds: proves the receive mechanics with packets of known format.
struct BleStats {
  uint32_t ok, crcErr;
  int rssiMax;
  uint8_t nAddr;
  uint8_t addr[8][6];     // distinct advertiser addresses (first 8), as sent (little endian)
  int8_t rssi[8];
  uint8_t type[8];        // PDU type (low 4 bits of the header)
  bool fault;             // radio timeout
};
BleStats bleTest(uint8_t channel, uint32_t ms);

}  // namespace radio
