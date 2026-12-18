// Lindby Lumaro remote frame builder (no hardware dependencies, also builds on a PC).
//
// The remote sends an 802.15.4-style DSSS frame at 1 Mchip/s. Seen by a 1 Mbit FSK receiver
// (h = 0.5), every 4-bit symbol is a fixed 32-chip pattern, so the frame can be sent as a plain
// 1 Mbit bit stream. See docs/protocol.md.
#pragma once
#include <stdint.h>

namespace lumaro {

constexpr int MAC_LEN = 15;
constexpr int PRE_SYMBOLS = 8;                                   // preamble: 8 x symbol 0
constexpr int SYMBOLS = PRE_SYMBOLS + 4 + 2 * MAC_LEN + 1;       // + SFD, PHR, MAC, 1 trailing 0
constexpr int CHIP_BYTES = SYMBOLS * 4;                          // 172 bytes = 1376 chips

struct Remote {
  uint8_t id[2];   // MAC bytes 5-6
  uint8_t b12;     // MAC byte 12 (F8 for remote 1, F4 for remote 2; meaning unknown)
};

// MAC layout: 00 27 AB 0B 29 | id id | seq | group | b9 | b10 | sum | b12 | CRC lo | CRC hi
void buildMac(const Remote &r, uint8_t seq, uint8_t group, uint8_t b9, uint8_t b10,
              uint8_t mac[MAC_LEN]);

// MAC -> chip stream in time order, packed MSB first (byte 0 bit 7 = first chip on air).
void buildChips(const uint8_t mac[MAC_LEN], uint8_t out[CHIP_BYTES]);

uint32_t symbolChips(uint8_t nibble);                // 32 chips, first chip = bit 31
uint16_t crcKermit(const uint8_t *d, int n);        // 802.15.4 FCS

// ---- receiving ----
// The receiver syncs on the SFD: 40 chips = symbol 7 (as before A) + first 8 chips of symbol A.
// (Symbol 7 alone also occurs inside the preamble, 7 + 8 chips of A does not.)
constexpr int RX_SYNC_BYTES = 5;
constexpr int RX_SYNC_OFFSET = PRE_SYMBOLS * 4;               // in chip bytes of buildChips()
// After the sync: the rest of symbol A (3 bytes), then PHR + MAC = 32 symbols of 4 bytes.
constexpr int RX_SKIP = 3;
constexpr int RX_BYTES = RX_SKIP + (2 + 2 * MAC_LEN) * 4;    // 131

void rxSync(uint8_t out[RX_SYNC_BYTES]);                     // the 40 sync chips, MSB first

// Decodes the bytes received after the sync. Returns true if PHR = 15 and the CRC is right.
// maxErr = chips per symbol that may be wrong (the last chip of each symbol is ignored).
bool decodeRx(const uint8_t rx[RX_BYTES], uint8_t mac[MAC_LEN], int maxErr = 4);

}  // namespace lumaro
