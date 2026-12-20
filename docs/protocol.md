# Lindby Lumaro remote – protocol

Everything here was measured on two original remotes (Art.-No. 10027013, PCB "LAMDEN Lighting
CCT+RGB-31Key", REV 2.0) with an nRF24L01+ receiving at 1 Mbit. The detailed history and
evidence (log files, test runs) is in [research-log.md](research-log.md).

## Radio

| Parameter | Value |
|---|---|
| PHY | IEEE 802.15.4-style DSSS (O-QPSK, 16 symbols × 32 chips, standard chip code), but at **1 Mchip/s** (half the standard rate) = 125 kbit/s |
| Seen by an FSK receiver | 1 Mbit GFSK/MSK, modulation index 0.5: every symbol is a fixed 32-bit pattern (below) |
| Frequencies | **2404, 2407, 2442, 2445, 2472, 2475 MHz** as seen by the nRF24 (±1 MHz), every tap on all six. Three pairs 3 MHz apart; both members of a pair carry the same frame (same byte-11 constant). Whether both members are real carriers or one is a receiver image is **not verified** (see below) |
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
| 11 | (sum of bytes 0–10 + K) & 0xFF, **K depends on the frequency band**: 0x56 on 2404/2407, 0x7C on 2442/2445, 0x9A on 2472/2475 MHz (= 0x52 + lower MHz − 2400). So the frame (and its CRC) differs per band. |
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

## Lamp behaviour (observed with the original remote, 2026-12-18)

| Function | Behaviour |
|---|---|
| Brightness | 15 taps from the highest to the lowest level (16 levels). The 10 % preset is **one tap above the lowest level**; presets 10 / 20 / 50 / 75 %; "+" works above 75 % up to the maximum |
| Colour temperature | 20 steps. WW = warmest, CW = colder (~75 % warm), DL = bluer, CDL = coldest |
| Independence | brightness and colour don't affect each other |
| Holding +, −, warmer, colder | fades continuously (codes \| 0x80, then \| 0xC0) |
| Ends | extra taps at the lowest/highest step change nothing |
| Holding +/−/warmer/colder | fades smoothly, starting at once (no visible steps); whole brightness range ≈ 5 s, whole colour range ≈ 5–6 s |
| After switching the power on | 100 %, warmest |
| ED | "easy dim": dims to a low level |
| Lock | locks the remote ("button lock") |
| M ON / M OFF | memory function on/off (per manual); did not survive a full power cut in the user's test |

Not yet known: the exact percentages of the steps, the real Kelvin values, the exact positions of
CW and DL on the 20-step scale, the positions of the 20/50/75 % presets on the 15-tap scale (assumed linear: taps 3 / 7 / 11 above the lowest level).

## Timing (one tap)

Measured with `tx_pattern.py` (2026-12-18), board clock in ms:

- On any one frequency a frame comes every **8.16 ms** (least-squares fit over 2019 frames), i.e.
  6 slots of 1.36 ms; one frame is 42 symbols × 32 µs = 1.344 ms, so the remote retunes in ~16 µs.
- Interpretation "each frame on all six frequencies in turn, back to back" fits the timing. Not
  possible: "3 frequencies × (A + B)" (a tap is always one block of A frames followed by one block
  of B frames: 55 A→B changes in 55 taps, never B→A) or "3 frequencies × 2 frames" (no two frames
  on one frequency closer than 5 ms: 0 of 1959 gaps). Still possible: 3 real carriers + 3 images in
  the nRF24 (then only 3 slots of each round would be used).
- **Type A** (byte 10 = code) for **~130–145 ms**, then **type B** (byte 10 = 00) for **~600 ms**,
  same counter. Total ~770 ms, ~550 frames.
- Order of the frequencies within a round: not measured yet.

### Our transmitter (nRF52840) is slower per frame – expected

The nRF52840 needs a ramp-up for every frequency change: ~40 µs with fast ramp-up (used), 140 µs
without (nRF52840 product specification, tTXEN,FAST / tTXEN), plus its own 8-bit preamble (8 µs).
Expected slot ≈ 40 + 8 + 1376 µs ≈ 1.43 ms instead of 1.36 ms, round of 6 ≈ 8.6 ms instead of
8.16 ms, so ~5 % fewer frames per tap. This is not a bug; the firmware measures and reports the
real values (ramp, frame and slot time per burst) in every "ok sent" line. A receiver that syncs on
each frame's preamble and SFD does not depend on the round timing.

## Verified by the lamp (2026-12-19)

**The lamp reacts to frames sent by the nRF52840** (`firmware/nrf52840-transmitter`, `tools/send_test.py`):
remote 1 (ID 2EA5, byte 12 F8), group 2, buttons "G2 ON" (05) / "G2 OFF" (14), 14 taps with counters D3–E0.
Sent exactly as described above: preamble 8 × symbol 0, SFD, PHR, 15 MAC bytes with the band-dependent byte 11,
on all 6 frequencies (2404, 2407, 2442, 2445, 2472, 2475), BLE 1M modulation (±250 kHz) with the radio's own 8-bit
preamble in front, A block ~146 ms (17 rounds) + B block ~602 ms (70 rounds), round ≈ 8.6 ms, +8 dBm
(the firmware's default has been 0 dBm since 2026-12-19; since 2.0.0, 2026-12-20, 0 dBm is also
the cap, set at build time).
This confirms the frame format, the chip coding, the checksum rule (byte 11) and the CRC.

## Pairing (from the manual, not yet recorded)

Hold the group button while switching the lamp on; the lamp blinks once. The lamp never
transmits and the remote never listens, so pairing must store the remote ID (and maybe byte 12)
in the lamp.

## Open questions

- Does the lamp check the counter? Counter D3 (one above the last *recorded* value D2 of 2026-12-18) worked,
  although the real remote had been pressed many times since without being recorded → the lamp does not seem
  to require a counter above the real remote's (not proven: the remote's current counter is unknown).
  User test: lamp switched OFF with the real remote, then ON with the console → works. The real remote had been
  pressed many times that day, so its counter was almost certainly past our D3–E0 → the lamp evidently accepts
  counters below the remote's latest one. Still possible: it drops a frame whose counter equals the previous
  one (repeat filter for the many frames of one tap) – our sender changes the counter on every tap anyway.
  Not yet confirmed: whether the real remote still works right after the bridge has sent higher counters. If
  the lamp does check counters, the original remote may be ignored for up to `seq_boot_offset` (32) presses
  after a bridge reboot. To be verified in the lamp test.
- Which parts are really needed (all 6 frequencies? both A and B blocks? the B block's length?) – to be
  narrowed down with `only <MHz>`, `ams` / `bms`.
- Meaning of byte 12.
- Frequency order within a round, and whether 2407 / 2445 / 2475 (or the even ones) are real
  carriers or nRF24 images: to be measured with the nRF52840 (`survey`, a different receiver
  design) and decided for good by lamp tests with `only <MHz>`.
- Byte 11 not yet checked for groups 3 and 4, counter rollover FF→00, and remote 2 on the 2404 and
  2442 bands (backlog in research-log.md).
