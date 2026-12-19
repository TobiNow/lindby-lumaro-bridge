#pragma once
#include <stdint.h>

struct TxCfg {
  uint8_t id[2];     // remote ID = MAC bytes 5-6
  uint8_t b12;       // MAC byte 12 (per remote)
  uint8_t seq;       // next sequence counter value
  uint8_t offset;    // PDU bytes before the AdvData (header + extended header), for the whitening
  uint8_t chan;      // BLE secondary channel index the data is whitened for (0 = 2404 MHz)
  uint8_t pre;       // preamble symbols
  uint8_t events;    // advertising events of frame type B (b10 = 00) per send (20 ms apart)
  uint8_t anon;      // anonymous advertising (no AdvA in the extended header)
  uint8_t power;     // esp_power_level_t index 0-9 (-24 dBm + 3 dBm steps, capped at +3 dBm)
  uint8_t eventsA;   // events of frame type A (b10 = code) before the type-B frames (0 = only B)
};
extern TxCfg tx;

void txInit();
void txReconfigure();
void txStatus();
void txDump(uint8_t group, uint8_t code);
bool txSend(uint8_t group, uint8_t code);
