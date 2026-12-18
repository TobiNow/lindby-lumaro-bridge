# Lindby Lumaro remote – protocol

Everything here was measured on two original remotes (Art.-No. 10027013, PCB "LAMDEN Lighting
CCT+RGB-31Key", REV 2.0) with an nRF24L01+ receiving at 1 Mbit. The detailed history and
evidence (log files, test runs) is in [research-log.md](research-log.md).

## Radio

| Parameter | Value |
|---|---|
| PHY | IEEE 802.15.4-style DSSS (O-QPSK, 16 symbols × 32 chips), but at **1 Mchip/s** (half the standard rate) |
| Seen by an FSK receiver | 1 Mbit GFSK/MSK, modulation index 0.5: every symbol is a fixed 32-bit pattern (below) |
| Frequencies | **2404, 2407, 2442, 2445, 2472, 2475 MHz** (all six used for every frame) |
| Whitening | none |
| Frame check | standard 802.15.4 FCS (CRC-16/KERMIT) plus an 8-bit sum |

Standard 802.15.4 radios (2 Mchip/s, e.g. ESP32-C6, Zigbee dongles) can't receive or send it.
A radio with raw 1 Mbit GFSK at h = 0.5 and long packets (nRF52840) can.

## Symbols as on-air bits

Base word (symbol 0): `C0EF5CD9`, first chip = most significant bit.

- Symbol n (0–15): rotate the base word **left by 4·((8 − n) mod 8)** chips; for n ≥ 8 invert all chips.
- **Boundary rule:** the last chip of a symbol is inverted when exactly one of it and the next
  symbol is in {2, 3, 4, 5, A, B, C, D}. (The FSK view of the O-QPSK phase at the symbol boundary;
  measured over 212 symbol pairs, no exceptions.)
- Bytes are sent **low nibble first**.

## Frame

```
preamble 8 × symbol 0 | SFD A7 | PHR 0F (15 bytes) | MAC 15 bytes
```

| MAC byte | Content |
|---|---|
| 0–4 | `00 27 AB 0B 29` (constant, both remotes) |
| 5–6 | remote ID (remote 1 `2E A5`, remote 2 `5F 29`) |
| 7 | counter, +1 per button action, independent per remote |
| 8 | group currently selected on the remote (0 = none yet), sent with every button |
| 9 | code \| flags: tap = code, held 0.4–2.5 s = code \| 0x80, held longer = code \| 0xC0 (each stage has a new counter value) |
| 10 | type A frames: code (byte 9 & 0x3F); type B frames: 00 |
| 11 | (sum of bytes 0–10 + 0x9A) & 0xFF |
| 12 | per remote: `F8` (remote 1), `F4` (remote 2), meaning unknown |
| 13–14 | CRC-16/KERMIT over bytes 0–12, low byte first |

## Button codes

| Code | Button | Code | Button | Code | Button | Code | Button |
|---|---|---|---|---|---|---|---|
| 01 | ON | 09 | OFF | 11 | + | 19 | G1 OFF |
| 02 | DL | 0A | M OFF | 12 | warm | 1A | 50 % |
| 03 | cold | 0B | night | 13 | timer 10 min | 1B | WW |
| 04 | lock | 0C | G1 ON | 14 | G2 OFF | 1C | ED |
| 05 | G2 ON | 0D | timer 20 min | 15 | G3 OFF | 1D | 75 % |
| 06 | G3 ON | 0E | timer 30 min | 16 | 20 % | 1E | M ON |
| 07 | G4 ON | 0F | timer 60 min | 17 | CW | 1F | CDL |
| 08 | G4 OFF | 10 | 10 % | 18 | − | | |

## Timing (one tap)

Measured with `tx_pattern.py` (2026-12-18), board clock in ms:

- The remote sends each frame on **all six frequencies in turn, back to back**. On any one
  frequency a frame comes every **~8.2 ms** (6 × ~1.37 ms; one frame is 42 symbols × 32 µs = 1.34 ms).
- **Type A** (byte 10 = code) for **~130–145 ms**, then **type B** (byte 10 = 00) for **~600 ms**,
  same counter. Total ~770 ms, ~550 frames.
- Order of the frequencies within a round: not measured yet.

## Pairing (from the manual, not yet recorded)

Hold the group button while switching the lamp on; the lamp blinks once. The lamp never
transmits and the remote never listens, so pairing must store the remote ID (and maybe byte 12)
in the lamp.

## Open questions

- Does the lamp check the counter? (A counter just above the real remote's did not help with the
  ESP32 BLE transmitter, but that transmitter also sent far fewer frames on fewer frequencies.)
- Meaning of byte 12.
- Frequency order within a round.
