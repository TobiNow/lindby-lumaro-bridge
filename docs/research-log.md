# Lindby Lumaro remote – reverse-engineering notes

Goal: record and decode the 2.4 GHz protocol of the Lindby **Lumaro** track-light remote
(Art.-No. 10027013, PCB "LAMDEN Lighting CCT+RGB-31Key", single unmarked SOP16 chip,
16 MHz crystal), so it can later be cloned (CC2500 + ESPHome, like
[lindby-velua-rf-bridge](https://github.com/HenrikBiscuit/lindby-velua-rf-bridge)).

Last updated: 2026-12-20

> **Raw logs are not published.** Paths like `logs/device-monitor-….log` below refer to the author's
> local serial captures (`logs/` and `*.log` are in `.gitignore`). The findings from them are written out
> in this file; the captures themselves are not part of the repository.

---

## 1. Findings so far

### Protocol

| Item | Status | Value / evidence |
|---|---|---|
| Sync word `B9 A1 99` @ 250 kbps (Velua protocol) | **Not received** | Recorder listened on 2402 / 2448 / 2479 MHz for ~15–40 s each while buttons were pressed, with a stable supply: no packets at all. Log `lindby-velua-rf-bridge/tools/nrf24-button-recorder/logs/device-monitor-261218-160504.log`. Caveat: see the 250 kbps note under "Hardware". |
| Channels | **3 bands found (centre channels not exact yet)** | RPD sweep, remote at ~30 cm, holding a button: three bands switch on and off together: **~2402–2411 MHz**, **~2440–2447 MHz** (strongest single channel: **2442 MHz** at 1 Mbps), **~2472–2479 MHz**. Bands look 6–8 MHz wide because the strong close signal also triggers neighbouring channels. Candidates: 2406 / 2442 / 2475 MHz, or the Velua values 2402 / 2448 / 2479 MHz. Log `nrf24-scanner/logs/device-monitor-261218-161119.log`. |
| Hopping | Likely 3-channel hopping, like Velua | All three bands are active at the same times. |
| Data rate | **1 Mbps (confirmed)** | Clean packets with the sync below only at 1M. |
| **Remote signal (found!)** | **≈ 1 Mbps, received with the nRF24 in 2 Mbps mode** | Promiscuous capture at **2M** (address 00AA/0055, button held): on **ch 7, 45, 75 (2407 / 2445 / 2475 MHz)** packets come in during the hold every ~50 ms with ~130 identical leading bits. The 2M samples come **in pairs** (`10`/`00` or `01`/`00`) → the actual signal is **~1 Mbps**, with a frequency deviation the nRF24 can't follow in 1M mode (hence no hits at 1M), but can in 2M mode (larger deviation, wider bandwidth). Downsampled to 1M bits, a 32-bit word appears repeatedly: **`C0 EF 5C D9`** (also inverted: `3F 10 A3 26`), **the same on ch 7 and ch 45** → no channel-dependent whitening. Counts (≤ 2 bit errors): ch7 2M 00AA 115/362 PRESS packets, ch45 2M 0055 172/472, ch45 2M 00AA 129/534, ch75 2M 00AA 80/444; neighbouring channels 4, 10, 42, 78 ≈ 0. STOP hits only in the first ≤ 1.1 s after release (trailing transmission). Practically impossible by chance. Further sign: on ch 7/10/42 at 2M the noise drops to **0 packets** while the button is held (the strong remote signal captures the receiver). Log `capture-261218-165718.log`. |
| Receive method (from now on) | **Word as address, 2M, two pipes** | Promiscuous `0055`/`00AA` at 2M is unreliable: in `label-261218-170524.log` **0 packets** during every hold (the remote's signal captures the receiver but doesn't match the short pattern). Instead: the word as **2M sample pattern**, 5 bytes, both sample phases at once: pipe 0 `A8AA22A0A2` (1-bit → `10`, phase A), pipe 1 `5455115051` (1-bit → `01`, phase B). Both correspond to the 1M bits `EF 5C D…` of `C0EF5CD9`. Without pressing: 0 noise packets. Scanner firmware: new command `&<hex>;` (second address on pipe 1); `label_run.py --addr2`. |
| Modulation / coding | **DSSS like IEEE 802.15.4 (Zigbee PHY), 16 symbols × 32 chips** | Run `label-261218-170958.log` (ch45, 2M, word addresses, 12 buttons, ~300 packets each, 0 noise). Decoded to "1M" chips, the data consist of 32-chip blocks; **95% of all blocks** (14,849 of 15,652) match one of 16 candidates with ≤ 2 errors: **`C0EF5CD9` rotated by 4·k chips (k = 0…7) and their inverses**. That's exactly the structure of the 802.15.4 symbol set (symbols 1–7 = rotations of symbol 0 by 4 chips, 8–15 = "conjugated" variants). Notation: `Rk` = rotated left by 4k chips, `Ik` = inverted. Under the 802.15.4 mapping (symbol n = rotated right by 4n → `Rk` = symbol (8−k) mod 8, `Ik` = 8 + (8−k) mod 8), the sequence `R0 R0 R1 I6` = symbols `0 0 7 A` = **preamble + SFD 0xA7** (seen 5–12× per button) → hint, not proof. Channels 2445 / 2475 MHz = 802.15.4 channels 19 / 25 (2405/2410 = ch 11/12 near our ~2407). **Discrepancy:** symbol duration measured = 32 µs (64 samples at 2M, "chips" appear as sample pairs), standard 802.15.4 = 16 µs (2 Mchip/s) → either a half-rate variant (1 Mchip/s) or a mistake in my sample interpretation. |
| Frame structure | **Preamble/SFD seen, payload not yet** | All 12 buttons give identical windows (`R0 R0 R0 R0`, `R0 R0 R0 R1`, …) → our 128-chip windows (4 symbols, nRF24 limit 32 bytes) only cover the **preamble/SFD**, because the address triggers on symbol 0 (the preamble). The button data is in the later part of the frame. |
| **Chip rate (decisive test)** | **~1 Mchip/s = HALF the 802.15.4 standard rate** | `capture-261218-173656.log`, button held 5 s per combination, ch 7/45/75: **plain word** `C0EF5CD9C0` (pipe 1 inverse `3F10A3263F`) at **1M: 450–464 packets** on all 3 channels, at **2M: 0 / 0 / 25**. Control "doubled word" `A8AA22A0A2/5455115051`: 2M 200–400, 1M 0. → The nRF24 at **1M receives the signal natively** (99% of 32-chip blocks ≤ 2 errors, 8 symbols per packet). **ESP32-C6 / standard 802.15.4 radios (2 Mchip/s) can neither receive nor transmit it → don't order the C6.** |
| **SFD confirmed** | **`0xA7` after the preamble** | At 1M, 388× `R0 R0 R0 R0 R0 R0 R0 R1 I6` = symbols `0 … 0 7 A` (802.15.4 mapping) → preamble + SFD 0xA7 as in IEEE 802.15.4, just at half rate. Other packets already show the varying data symbols after it. |
| **First decoded frames (G1 ON, 1M)** | Symbol nibbles (on-air order, 802.15.4 low nibble first) | Most common 8-symbol windows: `0000007A` (preamble + SFD), `0072BAB0` / `072BAB09`, `000007AF`, and **channel-dependent** windows: ch7 `01810128`, ch45 `01810358`, ch75 `8001810D`/`01810D78`, plus `01C10…` variants. → Parts of the frame **differ per channel** (channel number or counter in the frame?). So fingerprints are only comparable on the same channel. |
| **EXACT FREQUENCIES (freq_scan.py, 2026-12-18)** | **6 channels: 2404, 2407 · 2442, 2445 · 2472, 2475 MHz** | Log `freq-261218-184538.log`, ON held, 1 MHz steps: frames 2404: 53, 2407: 60, 2442: 8, 2445: 38, 2472: 15, 2475: 42; ±1 MHz neighbours ≈ 0 (2471: 2, 2477: 5, 2443/2446: 1) → centres exact to 1 MHz, receiver very selective. The 3-MHz-lower peaks decode with normal polarity (an image would be inverted) → real transmissions. *(Review 2026-12-18: plausible but not verified, see the entry "Frequency pairs: real carriers or images?" below.)* **2404 / 2442 / 2472 MHz = BLE channels (index 0 / 18 / 33)** → BLE transmit route (ESP32-S3) possible in principle. |
| **REMOTE ID (second remote, 2026-12-18)** | **Bytes 5–6 = remote ID; byte 12 also per remote; checksum = sum(b0..b10) + 0x9A** | `walk_frame.py --start 7AF0`, ON held on both remotes, both CRC OK. Remote 1: `00 27 AB 0B 29 2E A5 49 00 C1 01 7E F8 21 9B`. Remote 2: `00 27 AB 0B 29 5F 29 E9 00 C1 01 D3 F4 49 F0`. → bytes 0–4 `00 27 AB 0B 29` identical (header/product), **5–6 ID** (`2E A5` / `5F 29`), counter independent per remote, byte 12 `F8` / `F4`. Checksum byte 11 = (sum of bytes 0–10 + 0x9A) & 0xFF, true for all 7 complete frames of both remotes (the earlier "+0x73" was remote 1's ID folded in). Pairing (hold group button after power-on) presumably stores the ID in the lamp → a clone can use its own ID and be paired as an extra remote. `remote_id.py` now shows which remote sent a frame. |
| **Symbol-boundary rule (on-air bits, 2026-12-18)** | **The last chip of a symbol is inverted when exactly one of it and the next symbol is in {2,3,4,5,A,B,C,D}** | Measured over 212 symbol pairs in all logs, every pair 100 % deterministic (no exceptions). Probably an artefact of the O-QPSK/MSK → FSK view. With this rule the rebuilt bit stream (`remote_id.onair_hex()`) matches received windows **bit-exactly** (936 windows with 0 errors; remaining errors spread evenly over all chip positions = noise). Consequences: nRF24 anchors (exact 40-bit match) must use it (`anchor()` does); old anchors "0 0", "2 5", "5 A" happened to have no flip, "7 A" has one → first `--start 7AF0` walk failed. **A transmitter must send exactly this stream.** |
| **BUTTON CODES (complete, 2026-12-18)** | **31 buttons = codes 0x01–0x1F, each exactly once** (byte 9 & 0x3F) | ON 01 · DL 02 · cold 03 · lock 04 · G2 ON 05 · G3 ON 06 · G4 ON 07 · G4 OFF 08 · OFF 09 · M OFF 0A · night 0B · G1 ON 0C · timer 20 min 0D · timer 30 min 0E · timer 60 min 0F · 10% 10 · + 11 · warm 12 · timer 10 min 13 · G2 OFF 14 · G3 OFF 15 · 20% 16 · CW 17 · − 18 · G1 OFF 19 · 50% 1A · WW 1B · ED 1C · 75% 1D · M ON 1E · CDL 1F. **Timer buttons are durations (row 1–4 = 10/20/30/60 min, from the user), not group buttons.** |
| **Byte 8 = selected group (correction)** | the group the remote currently has selected, sent with **every** button | Test log `remote_id-261218-181048.log`: before any group tap all buttons had 00; after tapping G1 ON every button (top buttons, timers) carried 01, after G2 ON 02, etc. So the command says which group it is for. In the walk, all held frames had 00 → **holding** a group button apparently does not select it (or holding means something else, e.g. pairing?). |
| **FRAME FULLY DECODED (walk_frame.py, 2026-12-18)** | `preamble 0×8 · SFD A7 · PHR 0F · MAC 15 bytes`, **FCS = standard IEEE 802.15.4 CRC-16 (KERMIT, low byte first) – verified on 5/5 complete frames** | MAC bytes: **0–6** `00 27 AB 0B 29 2E A5` constant (remote ID?) · **7** sequence counter (+3 per held press in the walk) · **8** group (01–04 for group buttons, **00 for top buttons**) · **9** flags\|code (0xC0 = held; tap frames: code) · **10** code (or 00 in tap frames, type B) · **11** `(b7+b8+b9+b10+0x73) & 0xFF` (verified 6/6) · **12** `F8` · **13–14** FCS. Walked frames (held): G1 ON `…A5 7F 01 CC 0C CB F8 69 7F`, ON `…82 00 C1 01 B7 F8`, + `…85 00 D1 11 DA F8 0D 23`, G1 OFF `…88 01 D9 19 EE F8 4E EF`, G2 ON `…8B 02 C5…`, ON after G2 `…8E 00 C1 01 C3 F8 95 0A`, + after G2 `…91 00 D1 11 E6 F8 13 6E`. **Top-button frames do not contain the group**: ON/+ are identical in group 1 and 2 except for the counter → the lamp must remember the last group button. Group button codes: G1 ON 0C, G1 OFF 19, G2 ON 05. Since the whole frame incl. CRC is known, valid frames can be **generated** (any counter value). Open: does the lamp check the counter (replay protection)? |
| Frame layout (partly decoded, superseded by the row above) | 802.15.4-like frame: `preamble 0×8 · SFD 7A · PHR F0 (= 15 bytes) · MAC 15 bytes` | Nibbles on air low nibble first (confirmed by the carry 0x1F → 0x20 in the counter). MAC so far: `00 27 AB 0B ?9 ?? ?? ?? · 00 · CODE · 00/CODE · SUM · F8 · CRC CRC` (top buttons, group 1). `?` = not seen yet (the nRF24 only sees 8 symbols after a "0 0" pair) → `walk_frame.py`. |
| **Button codes (top buttons, group 1)** | one byte per button | ON 01 · OFF 09 · 10% 10 · 20% 16 · 50% 1A · 75% 1D · CDL 1F · DL 02 · CW 17 · WW 1B · M ON 1E · M OFF 0A · + 11 · − 18 · cold 03 · night 0B · warm 12 · ED 1C · lock 04 · G1 timer 13. Group buttons (G1–G4 ON/OFF/timer) use a different layout (`… SUM ?? F8 CRC`), not decoded yet. |
| **Rolling counter** | **global press counter** | Two alternating frame types per press: A `CODE CODE SUM` and B `CODE 00 SUM`. SUM(B) − CODE goes up by exactly 1 per press across **all** buttons (learn run: 0x09 … 0x45 in order), SUM(A) = SUM(B) + CODE. So SUM is probably a sum checksum over a sequence byte (in the unknown middle part) plus the code. → The frames change with **every** press, and also the CRC. Replay would only work if the lamp ignores the counter. |
| Group dependence (superseded: frames do NOT contain the group for top buttons; the differing test windows were probably other frame positions/held frames) | Top-button frames seemed to change when another group was active | Seen in `remote_id.py test` (log `remote_id-261218-175036.log`): after switching groups the windows look completely different (e.g. `07B777B8`, `0ED8F97A`). Fingerprint recognition (TF-IDF) therefore fails → proper frame decoding is needed. |
| Available 802.15.4 hardware | User: **SONOFF Zigbee 3.0 USB Dongle Plus V2** (most likely **ZBDongle-E**, Silicon Labs EFR32MG21; the TI CC2652P is the older "Plus"/ZBDongle-P; to check via label, ZHA radio type EZSP/ZNP or USB ID 1a86:55d4 / 10c4:ea60). It's the **production coordinator** of the Home Assistant Zigbee network → don't use it as a sniffer (would need other firmware, network offline). **ESP32-S3 has no 802.15.4 radio** (WiFi + BLE only). Plan: **ESP32-C6** (802.15.4 + WiFi) as sniffer and later bridge. | |
| Consequences for hardware (updated after the speed test) | **TX candidate: a radio with raw 1 Mbps GFSK/MSK and long packets, e.g. nRF52840** | Not suitable: ESP32-C6/H2, CC2531, the SONOFF dongle (standard 802.15.4 only), CC2500 (≤ 500 kBaud), ESP32-S3 (no raw access). The nRF24 receives well at 1M, but can only transmit 32 + 5 bytes = ~9 symbols → too short for a full frame. Candidate for transmitting: **nRF52840** (e.g. dongle): its radio can send "Nordic proprietary 1 Mbit" / BLE-1M-like GFSK (modulation index ~0.5 ≈ MSK) with free addresses, no whitening and packets up to 255 bytes → the chip sequence can be sent as raw bits. **Not checked yet**; decide only once the full frame (length!) is known. |
| Consequences for hardware (old) | **To check** | **CC2500 (ordered) is probably not needed for this remote** – at most useful as a cross-check (RSSI scan in fine frequency steps → occupied bandwidth: ~1–1.5 MHz = half rate, ~2–3 MHz = standard 802.15.4). Priority: **ESP32-C6**. CC2500: max 500 kBaud, so it can't demodulate or transmit 1–2 Mchip/s DSSS → probably **not** the right tool for this protocol. If it's standard 802.15.4 (2 Mchip/s): an 802.15.4 radio (e.g. **ESP32-C6/H2**, nRF52840 dongle, CC2531) could receive and transmit full frames directly. If it's a half-rate variant: keep going with the nRF24 (2M mode, each chip as 2 bits). |
| Ruled out | | `EB E8 5F 75` (background device, see next row). Velua structure (`CC CC CC CC` + `B9 A1 99`). |
| `EB E8 5F 75` (background) | **Not the remote** – the user's phone (Bluetooth) or the lamp | `source_test.py` (log `source-261218-165033.log`, ch50, 1M, 15 s per phase): nothing 67 · mouse 64 · nothing 32 · (wired keyboard) 40 · nothing 76 · **remote held 94** · nothing **144** → constant, independent of the remote and the mouse. Earlier: | nRF24 RX address `EBE85F75` (4 bytes, on-air order, register LSByte first: `75 5F E8 EB`), CRC off. Preceded by a short `AA` preamble. Log `nrf24-scanner/logs/capture-261218-162756.log`. **Correction (label run + idle test):** all buttons (G1–G4 ON/OFF, top On/Off) give the **same** bytes, and on ch50 **189 packets in 30 s arrived without any button press**. So these packets most likely come from **another device that transmits continuously** (wireless mouse/keyboard? lamp receiver?). Being checked with `source_test.py`. |
| Packet structure | **Short packets, sent back to back** | Preamble `…AA AA` · sync `EB E8 5F 75` · **~5 data bytes** · gap · next packet. The next sync follows ~198 bits after the end of the previous sync (≈ 230 µs per packet at 1 Mbps). Everything in our 32-byte window after the ~5 data bytes is noise up to the next preamble. |
| Channels | **Clean packets on 4, 8, 16, 24, 34, 38, 42, 46, 50, 70, 74, 78** (2404, 2408, 2416, 2424, 2434, 2438, 2442, 2446, 2450, 2470, 2474, 2478 MHz) | Run 1: 0–12/38–50/70–82, run 2: all even channels 0–90 (each 3 s, 1M, sync EBE85F75). "Clean" = stable 5-byte variants with the known XOR pair. Garbled only (probably spillover from a neighbouring channel): 10, 20, 28, 30, 32, 40, 48, 52, 72, 76. **No** packets on odd channels (checked in run 1). Nothing at 54–68 or 80–90. 4 and 38 were clean only in run 1, nothing in run 2 → the remote hops across **many channels (≥ 12)**, irregularly; 3 s per channel misses some. Busiest: 34, 50, 70 (~35 packets / 3 s). Logs `capture-261218-162756.log`, `capture-261218-163436.log`. |
| Data / whitening | **Channel-dependent, linear** | Third variant seen (ch16, ch50): XOR difference to variant A = `70 01 38 10 00`, also the same across channels → real data (state/counter?), not noise. Per channel mainly 2 variants of the 5 data bytes, whose XOR difference is the same on **every** channel: `60 01 5D A0 00` (e.g. ch42 `85 BD EA AC FC` / `E5 BC B7 0C FC`; ch74 `9E E0 F3 BC D8` / `FE E1 AE 1C D8`). → the data are XORed with a per-channel mask (whitening like BLE) or contain the channel linearly. A brute force over simple LFSR whitening (7–9 bits, all taps/seeds, Fibonacci/Galois) found **no** match. Not needed for cloning by replay. |
| Sync candidate history | Found via promiscuous capture | Promiscuous capture (address `00AA`, 1 Mbps, ch 6 = 2406 MHz): 8 PRESS packets with identical 46 bits right after `00 AA`: on air **`00 AA` \| `EB E8 5F 75 82` + `100101`** \| then changing data. They arrive in groups (one burst per press, packets 50–100 ms apart). Also seen once on ch 48. Inverted: `FF 55 14 17 A0 8A 7D`. Known XN297 sync `71 0F 55` (also inverted/reversed) does **not** appear. Log `nrf24-scanner/logs/capture-261218-162002.log`. |

### Remote behaviour (from the user)

- Unlike Henrik's Velua remote, the Lumaro remote can be paired with **4 lamps / lamp groups**.
  At the bottom: **4 × ON and 4 × OFF** (one pair per group, plus a timer per row).
- The controls at the top (brightness, colour temperature, …) act on the **group whose ON/OFF
  button was used last**. → The group is very likely encoded in every packet; the same button
  should send different data per group.

### Remote hardware (from the user's photos, 2026-12-18)

- Front: Lindby, back label "Art.-No.: 10027013, Battery: AAA / AM-4 1,5V (2×), Frequency: 2.4GHz".
- PCB "LAMDEN Lighting CCT+RGB-31Key, 2022-10-27 REV:2.0", marking "G3732A".
  - **U1:** unmarked SOP16, single-chip 2.4 GHz SoC (no separate radio chip).
  - **Y1:** 16.000 MHz crystal ("HY"), C7/C8 load capacitors.
  - RF matching L1–L3, C3–C5 → **meander PCB antenna** at the top edge.
  - **LED1** (top edge, R1 = 2 kΩ "202"): presumably lights while transmitting → useful as a visual
    check of when the remote sends.
  - C1/C2 supply decoupling; battery contacts BT+/BT- (2 × AAA = 3 V).
- Key contacts K1–K31 (front of the PCB) → buttons (by position):

  | Contacts | Buttons |
  |---|---|
  | K1 / K2 | On (top left) / Off (top right) |
  | K3–K6 | 10 % / 20 % / 50 % / 75 % |
  | K7–K10 | CDL / DL / CW / WW |
  | K11 / K12 | M ON / M OFF |
  | K13 | + (wheel top) |
  | K14 / K15 / K16 | ❄ cold (left) / centre bulb/moon (night light) / ☀ warm (right) |
  | K17 | − (wheel bottom) |
  | K18 / K19 | ED / lock |
  | K20 / K21 / K22 | group 1: ON / timer / OFF |
  | K23 / K24 / K25 | group 2: ON / timer / OFF |
  | K26 / K27 / K28 | group 3: ON / timer / OFF |
  | K29 / K30 / K31 | group 4: ON / timer / OFF |

  Mapping by position on the photos; the electrical key matrix is not traced (relevant only for plan B,
  "ESP32 on the button contacts").

### Background RF at the test location

- A WiFi network on **WiFi channel 11** (≈ 2456–2468 MHz, nRF24 channels 56–68) is constantly
  active. Ignore that block; it's not the remote.
- Bluetooth from a phone is practically invisible to the sweep: its bursts are too short for the
  sampling.

### Hardware

- **ESP32-S3 clone (diymore, N16R8, "sparkleIoT XH-S3E"):** the **5Vin pin has no power over USB**
  as long as the solder jumper **"IN-OUT"** is open (measured: 5Vin ≈ 0 V, one IN-OUT pad
  ≈ 4.5 V). With it open, the nRF24 adapter (AMS1117) got no supply → `CONFIG 0x00 RF_SETUP 0x00`.
  The adapter's LED was lit only faintly, through back-powering via the signal pins.
- **Current solution:** nRF24 module **without the adapter, directly on the 3V3 pin**. That works
  reliably (`CONFIG 0x03 RF_SETUP 0x27`). A 10–100 µF capacitor at the module's VCC/GND is
  recommended.
- **Typical symptom of a power dropout:** floods of all-zero "packets" (thousands per second,
  physically impossible). The radio is then blind and unconfigured until it's reset.
- **250 kbps on this nRF24 module:** in the RPD sweep, **not a single hit** at 250 kbps over 3.5 min
  (not even the WiFi), but clear activity at 1M/2M. So at 250 kbps the detector of this module
  (probably a clone chip) doesn't work. Whether packet reception at 250 kbps works is **unconfirmed**.
  So the recorder's negative result (section above) is not fully conclusive.
- **`SETUP_AW = 0x00`** (2-byte address, undocumented) is accepted by the chip, so the
  promiscuous trick works.

### Wiring (ESP32-S3 ↔ nRF24L01+PA+LNA, direct)

| nRF24 | ESP32-S3 |
|---|---|
| VCC | 3V3 |
| GND | GND |
| CE | GPIO 9 |
| CSN | GPIO 10 |
| MOSI | GPIO 11 |
| SCK | GPIO 12 |
| MISO | GPIO 13 |
| IRQ | GPIO 14 |

Serial port: CH343 "COM" USB-C port → `/dev/ttyACM0`
(stable: `/dev/serial/by-id/usb-1a86_USB_Single_Serial_<serial>-if00`), 921600 baud.

---

## 2. Tools

| Tool | Location | Purpose |
|---|---|---|
| Button recorder (Henrik) | `lindby-velua-rf-bridge/tools/nrf24-button-recorder` | Only for sync `B9 A1 99` @ 250 kbps. Unchanged. |
| nRF24 scanner (our own) | `nrf24-scanner/` | Receive only. Sweep (RPD over channels 0–83; 0–125 until 2026-12-19) and capture (promiscuous, address 00AA/0055/AAAAAA/555555 or custom via `@<hex>;`, 2–5 bytes in on-air order, 250k/1M/2M). Keys: `s` `p` `x` `<n>c` `+` `-` `r` `a` `@…;` `t` `z` `?` |
| **Frame walker** | `nrf24-scanner/walk_frame.py` | Hold a button; the script moves the receive anchor (two symbols as a 40-chip address, pipes 0+1) step by step through the frame until all 15 MAC bytes are read, then tests CRC-16 variants (802.15.4/KERMIT, X25, XMODEM, CCITT-FALSE). Results in `walks.json`, log `logs/walk-*.log`. |
| **Button learn / recognise** | `nrf24-scanner/remote_id.py` | `learn` / `test` / `quiz` / `list`. Scanner at ch75 1M, addresses `C0EF5CD9C0`/`3F10A3263F`; each packet decoded into 8 symbol nibbles (Rk → (8−k) mod 8, Ik → 8 + (8−k) mod 8); fingerprint = 4-symbol sequences, TF-IDF cosine. Learned packets in `nrf24-scanner/buttons.json`, raw log `logs/remote_id-*.log`. |
| Labelled button capture | `nrf24-scanner/label_run.py` | One channel (default ch50, 1M, sync EBE85F75), prompts button by button (Enter, then press), shows distinct 5-byte packets per button, log `nrf24-scanner/logs/label-*.log` |
| Guided capture run | `nrf24-scanner/capture_run.py` | Steps the scanner through channel × rate × address combinations (also custom addresses, e.g. `--addrs EBE85F75`), prompts PRESS / STOP, log in `nrf24-scanner/logs/capture-*.log` |
| Startup check | `read_startup.py` | Resets the board, reads 5 s, checks the `CONFIG`/`RF_SETUP` line |

Setup: PlatformIO 6.2.0 via `uv tool install --python 3.12 platformio`. Serial port access
through the `uucp` group (Arch). Python with pyserial: `~/.local/share/uv/tools/platformio/bin/python`.

Flash (close the monitor first):
```
cd nrf24-scanner && pio run -e esp32s3 -t upload                                   # scanner
cd lindby-velua-rf-bridge/tools/nrf24-button-recorder && pio run -e esp32s3 -t upload   # recorder
```

---

## 3. Next steps

1. ~~Promiscuous capture on candidate channels~~ → done, sync candidate `EB E8 5F 75 …` @ 1M.
2. ~~Confirm the candidate~~ → confirmed: sync `EB E8 5F 75` @ 1M.
3. ~~Determine the full channel list~~ → ≥ 12 channels, irregular (see above). A longer
   measurement per channel would give the complete list; not needed for the next step.
4. ~~Meaning of the variants~~ → `label_run.py`: identical for all buttons; idle test: packets
   even without pressing → probably not the remote.
5. **Identify the source:** `source_test.py` (phases: nothing / mouse / keyboard / remote).
   2.4 GHz devices in the room (user): **Pulsar X2A wireless mouse**, the **Lumaro lamp** (on, ceiling),
   a **phone with Bluetooth**. Hypothesis **BLE connection** (phone ↔ e.g. watch/earbuds): fits
   1 Mbps, 4-byte access address (would be `0xAEFA17D7` LSB-first), even channels with 2 MHz
   spacing, channel-dependent whitening, 5 bytes = empty data PDU (2-byte header + 3-byte CRC),
   ~150 µs gap = BLE T_IFS. **But:** de-whitening with the BLE LFSR (x^7+x^4+1, init from the
   channel index, both bit orders) does **not** give a clean header (length ≠ 0) → not confirmed.
   Test: `source_test.py`, and a second run with the phone's Bluetooth off.
   → **Result:** packets in every phase, regardless of the remote and the mouse (keyboard is wired)
   → not the remote. Phone vs. lamp not distinguished yet (Bluetooth-off run missing); not relevant
   for the remote.
6. ~~2M test~~ → **remote found** (see "Remote signal"). Next: capture button by button on ch45 at 2M
   (`label_run.py --rate 2M --addr 0055`), decode offline (2M samples → 1M bits) and find the
   button-dependent bits.
7. Earlier options (kept for reference): (a) promiscuous at 2 Mbps + 1M on the band centres, background filtered out;
   (b) **CC2500** (arriving Dec 21–28) with `cc2500-raw-capture`: free choice of data rate/deviation/
   sync, also needed for transmitting; (c) plan B: ESP32 on the button contacts of a second remote
   (K1–K31 mapping above).
   If not the remote: go back to the sweep findings (3 bands react to button presses) and look for
   the remote's real packets with promiscuous capture, ignoring the `EBE85F75` packets.
5. Record all 31 buttons per channel (recorder variant with sync EBE85F75, 1M, payload 5–8 bytes,
   hopping over the found channels).
6. Clone: transmit by replay (first nRF24 for a test, otherwise CC2500). Decoding the whitening
   is optional.
3. If the nRF24 can't demodulate the remote: wait for the CC2500 (expected Dec 21–28) and use
   `cc2500-raw-capture` from Henrik's repo.

---

## 4. Log

- **2026-12-18:** Setup (PlatformIO, uucp). Recorder flashed. `CONFIG 0x00` → cause: open IN-OUT
  jumper. nRF24 moved directly onto 3V3 → OK. Recorder on 2402/2448/2479 @ 250k: no packets.
  Scanner written and flashed. Sweep: remote seen in 3 bands (~2402–2411, ~2440–2447,
  ~2472–2479 MHz); detector blind at 250k.
- **2026-12-18:** Guided promiscuous capture (24 combinations). Packet rate rises during PRESS in many
  combinations, including 250k (so packet reception at 250k basically works). Sync candidate found:
  `00 AA | EB E8 5F 75 82 (+6 bits)` @ 1M, ch 6. Scanner extended with a custom address (`@<hex>;`).
- **2026-12-18:** Capture with address `EBE85F75` @ 1M over channels 0–12/38–50/70–82: **sync confirmed**
  (181 packets, only even channels, 0 noise). Short packets (~5 data bytes) back to back,
  channel-dependent whitening, 2 variants per channel with a constant XOR difference `60 01 5D A0 00`.
- **2026-12-18:** All even channels 0–90 scanned: clean packets on 8, 16, 24, 34, 42, 46, 50, 70, 74, 78
  (plus 4, 38 from run 1) → hopping across ≥ 12 channels. Third variant (XOR `70 01 38 10 00`).
  User note: the remote controls 4 groups; the top controls act on the group selected last.
  `label_run.py` written for button-by-button capture.
- **2026-12-18:** `label_run.py` on ch50 (note: buttons were held, not tapped): **all buttons give the
  same 5 bytes** (`AC1B0F73E0` / `CC1A52D3E0`); after byte 5 only noise (50% bit agreement, no
  second packet at any offset, no slower data rate). Idle test without pressing: **189 packets / 30 s
  on ch50** → `EBE85F75` is probably **not** the remote. The earlier "confirmed" was premature.
  `source_test.py` written to identify the source.
- **2026-12-18:** Photos of the remote/PCB → hardware details and K1–K31 button mapping documented.
  `source_test.py`: `EBE85F75` packets constant in every phase → **not the remote** (phone Bluetooth
  or lamp). 250k promiscuous data checked again: no PRESS-only patterns, no `CC` runs. Status: the
  remote is visible only in the RPD sweep (3 bands), its packets aren't captured yet.
- **2026-12-18: Breakthrough.** Promiscuous capture at 2M/1M on the band centres (button held):
  remote signal on **ch 7 / 45 / 75**, ~1 Mbps (paired 2M samples), repeated word **`C0 EF 5C D9`**
  (and its inverse), the same on all channels. Tool: `capture_run.py --hold`.
- **2026-12-18:** Promiscuous `0055` at 2M fails during the hold (0 packets). Firmware: second address
  (pipe 1, `&<hex>;`); capture with the word as 2M sample pattern (`A8AA22A0A2` / `5455115051`):
  ~300 packets per button, 0 noise. Analysis: **16-ary DSSS like IEEE 802.15.4** (95% of blocks are one
  of 16 rotations/inversions of `C0EF5CD9`); windows only cover the preamble/SFD → button data not
  visible yet. Possible preamble+SFD `0 0 7 A` (= 0xA7).
- **2026-12-18: Speed test.** Plain word as address: 1M yes (~450 packets / 5 s on ch 7/45/75), 2M no
  → **~1 Mchip/s, half the 802.15.4 rate** → ESP32-C6 unsuitable, not ordered. nRF24 at 1M receives
  natively (99% clean blocks); **SFD 0xA7 confirmed** (388×). `capture_run.py` now also takes address
  pairs `A/B` (pipe 0/1).
- **2026-12-18:** `remote_id.py` written (learn buttons → recognise / quiz). Offline check on the speed
  test: 1–4 % noisy symbols at 1M. Observation: some G1 ON frame windows differ per channel.
- **2026-12-18:** Learn run of all 31 buttons + test: recognition works at first, then fails (always "G2 OFF")
  after group switches. Analysis: frames have a button code byte, a **global press counter** (in a
  SUM byte) and a CRC, and change with the active group → fingerprints are not enough. Partial frame layout
  and button codes recorded above. `walk_frame.py` written to read complete frames.
- **2026-12-18:** `walk_frame.py` run (7 buttons held, 5 complete): **complete frame decoded, FCS = standard
  802.15.4 CRC-16, checksum byte 11 = sum(b7..b10)+0x73.** Top-button frames carry no group. `remote_id.py`
  rewritten: decodes seq/group/code directly (anchors `D9C0EF5CF5` = "2 5", `F5CD9C0E26` = "5 A"), code
  table `codes.json` + built-in table; old fingerprint version at scratchpad `remote_id_fingerprint.py`.
- **2026-12-18:** Hardware conclusion after the frame decode: **not Zigbee**. Only the 802.15.4 *physical
  coding* (chips, SFD, PHR, CRC) at half rate; the MAC content is proprietary, one-way, with no network
  layer or joining → the lamp can't be added to a Zigbee network, and Zigbee radios can't hear it.
  Receiving: nRF24 (current setup) is enough. Transmitting: the full frame is 42 symbols = 1344 bits =
  168 bytes at 1 Mbit FSK, too long for the nRF24 (max 5+32 bytes per packet). Candidate:
  **nRF52840** (BLE_1Mbit mode h=0.5 ≈ MSK, whitening/CRC off, payload up to 255 bytes, raw bit
  stream = our chip stream). Not tested yet.
- **2026-12-18:** Test run with group switching: byte 8 is the **currently selected group** (sent with every
  button), not a property of the button. All 31 codes 0x01–0x1F mapped; the timer buttons are
  10/20/30/60 min. `remote_id.py` now identifies by code only and shows the target group. Old
  `codes.json` (group:code keys) moved to the scratchpad.
- **2026-12-18:** Recognition confirmed working by the user (all buttons, all groups). Fix for fast
  presses: `remote_id.py test` now reports every new (seq, code, group) after 2 identical frames instead
  of waiting for 0.6 s silence, so quick presses are separated and the answer comes faster.
- **2026-12-18:** From the user: **pairing = switch the lamp on, then immediately press and HOLD a group
  button.** (Explains why held group-button frames had group byte 00.) A second remote is available to
  check whether bytes 0–6 are a remote ID. `walk_frame.py --start 7AF0` reads the header of an unknown remote.
- **2026-12-18:** Walk with `--start 7AF0` (remote 1 + 2) failed at step 0: the anchor "7 A" never matched.
  Cause: the symbol-boundary rule (table above). Rule measured and built into `remote_id.anchor()` /
  `onair_hex()`; the model reproduces the received signal bit-exactly.
- **2026-12-18:** Second remote walked: ID = bytes 5–6 (`2E A5` vs `5F 29`), byte 12 F8/F4, checksum =
  sum(b0..b10)+0x9A. `remote_id.py test` recognises both remotes (anchor per remote in pipe 0/1).
- **2026-12-18:** `pair_capture.py` run 1 (`pair-261218-183132.log`, remote 1, G1; pairing done wrongly:
  button pressed *after* power-on, lamp did nothing). Findings: **a hold has 3 stages, each with a new
  counter value: press `b9 = code` (0–0.4 s) → held `code|0x80` (0.4–2.5 s) → long hold `code|0xC0`
  (from ~2.5 s)** (explains +3 per held press). Byte 10 = code or 00, checksum verified on the decodable
  frames. Phases 1 (normal) and 2 (power cycle) identical → the remote doesn't react to the lamp.
  **Lamp transmitted nothing after power-on** (phase 3: 0 packets on ch 7/45/75) and no foreign frames in
  phase 4. **Correct pairing per manual: HOLD the group button while switching the lamp ON.** Script
  fixed, re-run pending. Lamp currently paired with remote 1 on group 2.
- **2026-12-18:** `pair_capture.py` run 2 (`pair-261218-183622.log`, meant: remote 2 → G2, correct
  procedure). Lamp showed nothing. Analysis: **the frames came from remote 1**, not remote 2: the remote-2
  ID anchor got 0 frames; the received frames have byte 12 = F8 (remote 1; remote 2 = F4), and the
  counter (checksum → seq ≈ 0x59) continues remote 1's count. Remote 1 is already paired to G2, which
  probably explains no visible reaction. Hold went 12 s with stages G2 ON `05` → `85` → `C5` (from ~2.3 s).
  Again no foreign (lamp) frames. Next: label the remotes with `remote_id.py test`, retry with remote 2.
- **2026-12-18:** Remote 2 belongs to another lamp → **don't pair it to this lamp** (user's decision).
  Status pairing: one-way (remote never reacts to the lamp, lamp never transmitted in any test). Whether
  the lamp accepts a new ID can only be proven with a transmitter (nRF52840; plan: clone with its own ID
  on an unused group, e.g. G4). Open risk: **byte 12 per remote (F8 / F4)**, relation to the ID unknown
  (only 2 samples) → TX test first with a new ID + F8, fallback remote 1's ID. To check in the manual:
  pairing confirmation, max. remotes/groups per lamp, unpair/reset procedure.
- **2026-12-18:** Manual: **successful pairing = the lamp blinks once.** So no pairing happened in runs 1+2
  (run 2 = remote 1 re-paired to its existing group G2: maybe no blink when already paired, or a
  procedure/timing issue). Proposed: remote 1 → G3 (only changes this lamp, reversible) to record a
  confirmed pairing and see whether pairings add or replace.
- **2026-12-18:** Transmit feasibility with current hardware:
  - **nRF24: impossible** (hard limits): max on-air packet = 8 bit preamble (fixed) + ≤5 B address + ≤32 B
    payload = 296 bits; frame needs ≥ ~1100 bits (1344 with full preamble); ≥130 µs gap + new
    preamble/address between packets; no transparent/streaming mode; deviation ±160 kHz vs ~±250 kHz.
  - **ESP32-S3 built-in BLE: not ruled out.** BLE 1M = GFSK h≈0.5 ≈ MSK ≈ this signal (same idea as
    published "BLE chip sends 802.15.4" research, here at 1 Mchip/s). Frame bits as payload of a long
    BLE PDU (extended/periodic advertising, ≤ ~250 B; need ~170 B), whitening pre-compensated, BLE LSB-first
    bit order. **Hard precondition: BLE only transmits on even MHz (2402+2k)** → `freq_scan.py` measures
    the remote's exact centres. Odd → BLE route dead.

- **2026-12-18:** `freq_scan.py`: the remote uses **6 frequencies** (2404/2407, 2442/2445, 2472/2475 MHz); the
  even ones are BLE channels 0/18/33 → **ESP32-S3 BLE transmit route not ruled out.** Remaining unknowns:
  Espressif controller (channel restriction, ~170-byte payload in one AUX PDU), whitening/bit order,
  whether the lamp listens on the even channels. Plan: S3 test firmware sends via BLE, the nRF24 on the
  same board verifies the frames bit-exactly before any lamp test.
- **2026-12-18: TRANSMITTING WITH THE ESP32-S3's OWN BLE RADIO WORKS (verified over the air, lamp not yet).**
  Firmware = scanner + `src/lamp_tx.cpp` (NimBLE extended advertising, non-connectable; AdvData = the
  frame's chip stream, LSB-first per byte, pre-whitened; secondary channels restricted to {0, 18} with
  `ble_hs_hci_set_chan_class`). Whitening offset = **12 PDU bytes** (header 2 + ext header len/mode 1 +
  flags 1 + AdvA 6 + ADI 2), found by `tx_selftest.py`. Closed-loop test with a fake ID (12 34): the nRF24
  decodes our frames like the real remote's (seq/group/code correct); 171 windows bit-exact incl.
  checksum, byte 12 and CRC. About half of the advertising events land on 2404 MHz (the other half on
  2442 with wrong whitening = useless). Firmware frame data = Python reference `lamp_frame.py` byte for byte.
  Scanner-only firmware backed up in `nrf24-scanner/backup/main_scanner_only.cpp`. Lamp console:
  `lamp_console.py` (on/off/on2/off2, counter above the last remote-1 value, here 0x60).
- **2026-12-18:** First lamp test (`console-261218-190148.log`): off / off2 on BLE channels 0, 18, 33 →
  **lamp did not react.** Found: (1) console listened with the generic anchor (no echo check; fixed: ID
  anchors); (2) channel classification is refused if sent again within 1 s (rc 524, HCI "command
  disallowed"; harmless, fixed: only on change, ≥ 1.1 s apart); (3) **a real tap = ~100 ms type A frames
  (byte 10 = code), then ~300–400 ms type B (byte 10 = 00), same counter** — we had sent only type A.
  Firmware now sends A (5 events) then B (20 events) per command; `<n>g` + `<n>K` send any code
  (e.g. G2 OFF = 0x14). Re-verified with the fake ID: 15 frames decoded. Console: `g2on`/`g2off`,
  `code N G`, `eventsa N`.
- **2026-12-18:** Second lamp test (`console-261218-190704.log`): g2off / off / off2 on BLE ch 0/18/33,
  A+B taps, **echo decoded correctly every time** (ID, seq, group, code) → frames on air are right, but
  **the lamp still did not react.**
  Receiver-artefact test (`imgtest-*.log`, own BLE TX with fake ID): strong signal at 2404 is also
  decoded by the nRF24 tuned to 2408 (strong) and 2401 (weak); at −24 dBm only at 2404. The remote's
  even peaks (2404/2442/2472) do NOT match this ghost pattern (a real 2407 signal would also show at
  2411 – measured 0) → the remote really transmits on the even frequencies too.
  *(Review 2026-12-18: plausible but not verified, see "Frequency pairs: real carriers or images?" below.)*
  Open suspects: (1) counter – the lamp may have seen higher remote-1 values than our logs (presses
  outside logging); (2) the lamp may only listen on the odd frequencies; (3) frame density (we: ~1 frame
  per 40 ms on the target channel, remote: much denser, all 6 channels).
- **2026-12-18:** Counter-sync test by user: the nRF24 recognises the real remote only when the remote is
  quite close to the board. Expected: the nRF24 is a 1 Mbit FSK receiver reading a DSSS/O-QPSK signal
  "by accident", so its sensitivity for this signal is poor. This says little about our TX power (BLE TX
  at `11P` = about +9 dBm; ESP32-S3 max about +20 dBm at `15P`). Next check: `power 15`, board ~1 m from
  the lamp. Hardware option: the generic "Pro Micro nRF52840" (nice!nano clone, same nRF52840 chip) is
  acceptable instead of the Seeed XIAO nRF52840.
- **2026-12-18:** Third lamp test (`console-261218-192400.log`), counter synced: real remote heard at
  seq 0x79 (G2 ON, group 2), then g2off at seq 0x7A/0x7B/0x7C on BLE ch 0/18/33 at **+21 dBm**
  (`power 15`), echo correct every time → **lamp did not react.** Counter and TX power are ruled out.
  Remaining suspects: (1) the lamp listens on the odd frequencies 2407/2445/2475 MHz, which BLE cannot
  reach (BLE channels are on even MHz only); (2) frame density/timing (remote: dense frames on all
  6 frequencies; ESP32 BLE: ~1 frame per 40 ms, only about half on the target channel); (3) waveform
  details (BLE Gaussian FSK vs. real O-QPSK). All three need a radio we fully control →
  **decision: switch to the nRF52840** (Pro Micro nRF52840 or Seeed XIAO nRF52840).
- **2026-12-18:** New script `nrf24-scanner/tx_pattern.py` (receive only): measures the remote's
  transmit pattern per frequency (frames per tap, type A/B count and duration, gap between frames,
  board-clock ms timestamps). Listens on the group byte (anchor = byte 8 `0G`), so the window holds
  bytes 9-12; the counter is recovered from the checksum (seq = b11 − 0x9A − sum(b0..b6) − b8 − b9 − b10).
  Parsing checked against an old pairing log (seq 58/59/5A with 05 → 85 → C5, A and B frames).
- **2026-12-18:** **Transmit pattern measured** (`txpattern-261218-194204.log/.json`, remote 1, G2 ON,
  10 taps per frequency, nRF24 board-clock ms):
  - On every one of the 6 frequencies, frames arrive on a fixed **~8.2 ms grid** (gaps 8, 16/17, 24/25,
    33, 41, 49 ms = multiples of 8.2 ms; missing slots = nRF24 receive losses). One frame lasts ~1.35 ms
    (42 symbols × 32 µs), and 6 × ~1.37 ms ≈ 8.2 ms → **the remote sends each frame on all 6
    frequencies in turn, back to back, about 120 rounds per second.** Best case 2475 MHz seq CB: 97 frames
    with unbroken 8 ms gaps.
  - **One tap ≈ 770 ms:** type A (byte 10 = code) ≈ 130–145 ms (~16–18 rounds), then type B
    (byte 10 = 00) ≈ 600 ms (~75 rounds). The earlier estimate (100 + 300–400 ms) was too short.
    Per tap the remote therefore sends ~90 frames per frequency, ~550 in total.
  - Received frames per tap: even frequencies ~50–60, odd ~20–30 (the nRF24 hears the odd ones worse;
    the remote sends there with the same grid).
  - Missed taps: the counter jumps 0x53 → 0x7B (start of 2442) and 0x98 → 0xB8 (start of 2472) →
    ~40 and ~30 taps not received, then reception was stable. No frequency change between taps
    (every received tap showed A and B frames on its frequency); probably nRF24 reception/interference
    (2442 = Wi-Fi ch 7, 2472 = Wi-Fi ch 13).
  - Comparison ESP32 BLE (lamp did not react): 5 + 20 events at 20 ms on ONE frequency, ~half on target
    → ~12 frames per command vs. ~550 from the remote. **Frame density is now the main suspect**, next
    to the odd frequencies. The nRF52840 firmware will copy the pattern: rounds of 6 frequencies,
    A ~140 ms, B ~600 ms. Order of the frequencies within a round is still unknown (needs µs timing).
- **2026-12-18:** Research log moved into the new repository `lindby-lumaro-bridge` (this file);
  clean protocol summary in `docs/protocol.md`. New nRF52840 transmitter firmware
  (`firmware/nrf52840-transmitter`): BLE-1M GFSK, no whitening/CRC, 172-byte frame (4-byte address +
  168-byte payload = only the 8-bit hardware preamble extra), all 6 frequencies in turn, A 140 ms +
  B 600 ms. Frame code checked on the PC against two independent Python references (`tools/check_frame.py`,
  15 frames + 1 frame received earlier). Compiles (Adafruit Feather nRF52840 definition, app at 0x26000,
  `firmware.uf2` + `firmware.zip`); not flashed yet, board ordered (Pro Micro nRF52840, 2-pack).
- **2026-12-18:** nRF24 scanner moved into the repository (`tools/nrf24-scanner`, link at the old
  path `../nrf24-scanner`); the original project's MIT notice is kept there. New:
  - **nRF52840 receive mode** (firmware): syncs on the SFD (40 chips = symbol 7 + first 8 chips of A as
    a 5-byte address; symbol 7 alone also occurs inside the preamble at a 4-chip shift), reads the
    131 bytes after it = the **whole frame** in one packet, nearest-symbol decoding (≤ 4 chip errors,
    last chip ignored), PHR + CRC check. Reports `rx id .. seq .. group .. code .. b10 .. b12 .. rssi ..`.
    PC self test: 2000/2000 (sync never earlier in the frame at any bit offset; decoding with 0–3 chip
    errors per symbol; corrupted byte rejected). Not tested on the radio yet.
  - **`tools/bridge_console.py`**: drives the nRF52840, nRF24 listens as an independent ear (echo vs. real
    remote), counter automatically one above the highest seen. Tested against a simulated nRF52840.
  - Counter search in the logs now also reads the txpattern results: **remote 1 is at least at 0xD2**
    (the old console only found 0x7C).
- **2026-12-18:** **ESPHome side written** (`firmware/esphome`, ESPHome 2026.12.1 via `uv tool install
  esphome`, compiles: RAM 30 %, flash 11 %; not flashed, the ESP32-S3 keeps the nRF24 scanner for now).
  Entities: Group 1–4 switches (assumed state, ON/OFF always re-sendable), target-group select +
  23 buttons for the other codes, "Last remote press", diagnostics (signal, counter, transmitter
  connected). **State sync:** from `ok sent` confirmations and from `rx` lines of the original remote
  (same ID; group buttons, and ON/OFF with the selected group; held stages ignored); stored across
  restarts. **Manual correction:** "Group N state (no radio)" config switches and the API action
  `lumaro_set_group_state`. Counter kept on the ESP32 (restored, starts at 0xD2, follows the remote).
  nRF52840 firmware now also takes commands on a UART (TX P0.06, RX P0.08; USB write does not block
  without a host). PC test of the line parser against the firmware's exact print format: OK.
  Open hardware point: 5 V for the nRF52840 (bridge the ESP board's IN-OUT jumper or separate USB).
- **2026-12-18:** **Lamp behaviour (user, original remote):** 15 brightness steps (presets 10/20/50/75 %,
  "+" goes on above 75 %); 20 colour steps; WW = warmest, CW = colder (~75 % warm), DL = bluer,
  CDL = coldest; brightness and colour independent; holding +/−/warmer/colder fades; after power-on
  100 % warmest; ED = easy dim (low level, not useful); lock = locks the remote; M ON/OFF = memory
  (did not survive a full power cut).
  **ESPHome now has one light per group with brightness + colour-temperature sliders.** The ESP32 keeps
  an estimate per group (`lumaro.h`: on/off, brightness step 0–15, colour step 0–20) that follows every
  confirmed transmission and every press of the original remote (once per counter value, holds ≈ 3 steps),
  and a planner that presses one button at a time towards the sliders (presets / WW / CDL as jump points
  when cheaper or on a tie, otherwise steps; on/off first). PC simulation: 580,608 start/target cases all
  reach the target, avg 3.7 taps, max 17. Correction: "Group N resync" (forces jump points),
  "Group N state (no radio)". Lock removed from the buttons, Easy dim hidden. Estimate saved in flash via
  ESPHome preferences (ESPHome declares globals before includes, so the model state lives in lumaro.h).
  Compiles (RAM 31 %, flash 11 %).
- **2026-12-18:** ESPHome flashed onto the ESP32-S3 for an interface test (replaces the nRF24 scanner
  until further notice; back with `pio run -e esp32s3 -t upload` in `tools/nrf24-scanner`). Boot OK:
  Wi-Fi connected on the first attempt, API (encrypted) waiting for Home Assistant, all four lights
  set up. New test aids without the nRF52840: "Simulate transmitter" (the ESP32 confirms its own
  commands) and "Simulated nRF52840 line" (inject e.g. an `rx ...` line of the original remote).
- **2026-12-18:** Pro Micro nRF52840 power pins (seller's pinout picture): B+ and RAW are both
  "BATTERY+" (Li-ion input with charger, BOOST jumper 100 → 300 mA charge current); VCC is a 3.3 V
  output switched by P0.13. → Feed **ESP32 3V3 → RAW** (3.3 V = nearly empty cell); no need to bridge the
  ESP board's IN-OUT jumper. Rule: never plug the Pro Micro's USB in while RAW is fed from the ESP32
  (charger would push ~4.2 V into the ESP's 3.3 V rail). README diagram changed from 5V to 3V3.
- **2026-12-18 (review pass):** Answered a second reviewer's 7 points with evidence (scripts kept outside the repo).
  - **Byte 11 depends on the frequency band (NEW, important).** The same frame (remote 1, seq 60, C1 01, freq log)
    has b11 = 51 on 2404/2407, 77 on 2442/2445, 95 on 2472/2475. → b11 = (sum(b0..b10) + K) & 0xFF with
    K = 0x56 / 0x7C / 0x9A; the offsets 0x44 and 0x1E equal 2472−2404 and 2472−2442 MHz (K = 0x52 + lower MHz − 2400).
    All earlier walks were on 2475, so the old "+0x9A" was right only for that band. Checks: 7 complete walked frames
    (2475, b11 + CRC ok); 20 of 23 frames stitched from ID windows (b7–b9) + group windows (b9–b12) match the band
    rule, the 3 others are 2 off-band receptions at 2471/2477 whose b11 marks them as the 2404 / 2442 band signal, and
    1 single-window noise decode; txpattern: A frames (b10 = code) and B frames (b10 = 00) give the same counter in
    53/53 taps. The reviewer's "(b7+b8+b9+b10+0x73)" is the remote-1 form of the 2475 rule (fails on remote 2).
  - **Correction of the txpattern entry:** the "missed ~40 / ~30 taps" (0x53→0x7B, 0x98→0xB8) were the wrong band
    constant in `tx_pattern.py seq_of()`. With the band rule the counter runs 84…8D (2404), 8E…97 (2407), 99…AC
    (2442), AD…B6 (2445), B8, C0…C8 (2472), C9…D2 (2475): only 1 tap lost at each band change (+ a few on 2442/2472).
  - Consequence: the earlier ESP32 BLE frames on 2404 had the 2475 checksum → wrong b11 for that band (a possible
    extra reason why the lamp ignored them). The transmitter must build one frame per band.
  - Chip rate re-confirmed: 17,950 of 25,256 remote windows received at 1 Mbit match the 32-chip code bit-exact over
    224 chips; round period fit 8.160 ms over 2019 frames = 1.360 ms per slot vs 1.344 ms frame at 1 Mchip/s.
    The FSK word C0EF5CD9 is exactly the MSK form of the standard 802.15.4 symbol-0 chip sequence.
  - nRF52840 RADIO MODE values (nrf52840_bitfields.h): Nrf_1Mbit, Nrf_2Mbit, Ble_1Mbit, Ble_2Mbit, Ble_LR125Kbit,
    Ble_LR500Kbit, Ieee802154_250Kbit; no chip-rate field anywhere (SFD register only sets the SFD byte). → The native
    802.15.4 mode is 2 Mchip/s and cannot talk to this remote; my earlier suggestion to use it was wrong. BLE 1M stays.
- **2026-12-18 (implementation after the review, nothing flashed):**
  - **nRF52840 firmware:** one frame per band (byte 11 with the band K), one chip buffer per distinct
    K (3 for the default list), PACKETPTR and address set per frame. Runtime-configurable frequency
    list *and* frequency→K mapping (`freqs 2404:56,2407 ...`, `freqs default`), transmit subset
    (`only 2404`, `only all`), preamble length (`pre 1-24`), receive survey (`survey [s] [M|A-B ..]`:
    per frequency valid frames, sync matches, RSSI min/avg/max and the K values heard), `rx` lines now
    end with `k <K> mhz <MHz>`. Every burst is timed with the CPU cycle counter: ramp (TXEN→READY),
    frame (TXEN→DISABLED) and slot (start→start) min/avg/max in µs, printed in "ok sent". Fast
    ramp-up was already on. New hardware-free module `src/txplan.*` (list, mapping, plan, parsing).
    Build: RAM 6.5 %, flash 8.4 %, 0 warnings in our sources.
  - **Self-test sketch** `firmware/nrf52840-selftest` (first flash on a new board): LED 1 Hz, USB echo,
    Serial1 loopback on P0.06→P0.08, SoftDevice info block read directly (magic, ID, version) before
    calling `sd_softdevice_is_enabled`, chip ID, reset reason, TIMER4 interrupt rate (TIMER2 is avoided:
    the bootloader passes its version in TIMER2->CC[0]). Build OK, vector table at 0x26000,
    `TIMER4_IRQHandler` linked as our own (not the weak default).
  - **Python reference** `tools/lumaro_frame.py`: `build_mac(..., k)`, `band_k(mhz)`, `checksum_k()`,
    `chip_bytes(mac, pre)`. **Test data** `tools/testdata/captured_frames.json` (from the logs by
    `tools/capture_frames.py extract`, which has its own window decoder): 7 complete frames, 24
    stitched frames, 63 tx_pattern taps. `tools/check_frame.py` results: C++ vs Python 144 frames
    (K 56/7C/9A/00/FF, preamble 1/8/16/24) identical; C++ self tests (rx 2000/2000 incl. K read back,
    captured 51/77/95, defaultK, preamble lengths, txplan); complete 7/7 bit-exact; stitched 20/24
    match their channel's K, 4 cross-band receptions, 0 with a K of no band; A/B counter agreement
    54/54 taps; negative test (one constant for all bands) rejected; ESPHome header test OK.
    Note: classifying by K showed the 2 earlier "single-window noise" frames on 2475 both carry
    K 7C → the nRF24 tuned to 2475 occasionally hears the 2442/2445 band (like 2477, and 2471 hearing
    2404/2407). The nRF24 has spurious responses tens of MHz away.
  - **Tools:** `tx_pattern.py` decodes the counter with the band K and marks new results
    `"seq_rule": "band-K"`; `seq_corrected()` fixes older JSON files. `bridge_console.py` seeds the
    counter with the corrected values (still D2 from the logs). `remote_id.py` comment updated.
    `nrf24-scanner/lamp_frame.py` and `src/lamp_tx.cpp` (old ESP32 BLE transmitter) still use the
    single constant 0x9A; they are legacy and not used any more.
  - **ESPHome:** `last_seq` has its own flash slot (`seq_pref`), written and flushed
    (`global_preferences->sync()`) right after the counter is chosen, before the frame goes out;
    counters heard from the remote are saved with the next flash batch. After a reboot the counter
    starts at saved + `seq_boot_offset` (substitution, **default 2**). The final offset is decided
    after the lamp counter tests (c → b → a): if the lamp ignores old counters, a bigger jump costs
    nothing; if it enforces a window, the offset must stay inside it. Compiles (RAM 30.6 %, flash
    10.9 %). Flash wear: one NVS write per tap, wear-levelled; fine for normal use.
- **2026-12-18: Frequency pairs: real carriers or images? (status: plausible that all 6 are real, NOT
  verified).** How the earlier "real transmissions" conclusion was reached, and its limits:
  1. Polarity (freq_scan): the lower members of the pairs decode with normal chip polarity; a mirror
     image of an FSK signal would have inverted chips. *Limit:* it is not proven that the nRF24's
     image is mirrored (inverted); a spur from a non-mirrored mixing product keeps the polarity.
  2. Image test (`imgtest-*.log`, our own ESP32 BLE signal on 2404, nRF24 swept 2400–2412): frames on
     2404 (25), 2408 (13), 2401 (3), **0 on 2407**; at −24 dBm only on 2404. So one real carrier at
     2404 does not produce 2407 in the nRF24. And a real 2407 would show weakly at 2404 (like 2401 vs
     2404: 3 vs 25), but the remote's 2404 is as strong as 2407 (199 vs 197 windows in freq_scan).
     *Limits:* one carrier frequency (2404) and one power level/distance tested; the 2442 band was
     only partly swept (2438–2443, 2446); the ghost pattern depends on signal level; and the K
     cross-band receptions show the nRF24 has other spurious responses.
  3. Byte 11: both members of a pair carry the same K. Fits both readings (two real carriers with the
     same frame, or one carrier plus its image).
  4. Timing: 6 slots of 1.36 ms per 8.16 ms. "3 × (A + B)" and "3 × 2 frames" are ruled out (see
     protocol.md, Timing); "3 real + 3 images" (3 slots used, 3 idle) is not.
  **Plan:** (a) board B `survey` (nRF52840, different receiver design): a real carrier shows its
  highest RSSI at its own centre, an image appears weaker and/or only at certain levels; repeat at
  two distances. (b) Lamp tests with `only 2404`, `only 2407` etc. decide which frequencies are
  needed. Until then the firmware keeps the list and the mapping configurable.
- **2026-12-18: Backlog – byte 11 coverage gaps.** Not yet seen in any capture: groups 3 and 4,
  counter rollover FF→00, remote 2 on the 2404 and 2442 bands (remote 2 only on 2475, one frame).
  **Capture session once board B receives** (nRF52840 self-test passed, radio firmware on board B,
  `bridge_console.py --no-nrf24` or a serial monitor; every `rx` line carries counter, group, code,
  K and MHz and is only printed if the CRC is right):
  1. `rxfreq 2404`: remote 1: G3 ON, ON, +, G3 OFF; G4 ON, ON, −, G4 OFF (one tap each, 2 s apart).
     Repeat with `rxfreq 2442` and `rxfreq 2472`. Check: K = 56 / 7C / 9A, groups 3 and 4 in byte 8.
  2. Rollover: remote 1 was at D2 at the last capture; tap any harmless button (e.g. "+", lamp at
     maximum) until the counter passes FF → 00 (about 45 taps, fewer if it moved on since), with
     `rxfreq 2404`. Check that every frame still decodes (CRC) and K stays 56 across the wrap.
  3. Remote 2 (it belongs to another lamp and must never be paired to this one; pressing its buttons
     only matters if that lamp is in range): `rxfreq 2404`, then `rxfreq 2442`: 3 taps each.
     Check K = 56 / 7C with ID 5F29 and byte 12 F4.
  4. `survey 60` while holding a button repeatedly at ~30 cm, then at ~3 m (frequency-pair question).
  Save the console logs; `capture_frames.py` can be extended to read the `rx` lines into the test data.
- **2026-12-19: Board A (Pro Micro nRF52840) arrived – bootloader check and self
  test PASSED.** USB ID 239a:00b3 "nice!nano", drive NICENANO, `INFO_UF2.TXT`: UF2 Bootloader 0.6.0,
  Model nice!nano, Board-ID nRF52840-nicenano, **SoftDevice S140 version 6.1.1** (→ our builds fit, app at
  0x26000). Self-test sketch flashed by copying the UF2 (board re-enumerates as 239a:8029 "Feather nRF52840
  Express", our board definition). Report: part 52840 variant AAD0, 1024 KB / 256 KB; vector table 0x00026000,
  SCB->VTOR 0 (MBR forwards); bootloader version register 0x600; SoftDevice magic ok, id 0x008C (= 140),
  fwid 0x00B6, version 6001001, size 0x26000, **enabled 0**; USB echo ok; TIMER4 999–1000 interrupts/s; LED
  blinks; UART loopback with a wire 006→008: every ping returned (got +5 per 5 s). → toolchain, start address
  and interrupt forwarding (USBD, UARTE0, TIMER4) proven. Note: on this clone 006/008 are only labelled on the
  component side (top two pins of the left row, USB up).
- **2026-12-19: Radio firmware on board A; first receive test: NOTHING received.** Flashing: the 1200-baud
  touch did not bring up the UF2 drive (the Adafruit core's touch starts the serial DFU mode instead), so
  `pio run -t upload` (adafruit-nrfutil serial DFU) was used: "Device programmed". Status ok (ID 2EA5, 6
  frequencies with K 56/56/7C/7C/9A/9A, pre 8, rx on 2404 MHz). 2-minute listen on 2404 MHz
  (`logs/nrf52-rx-261219-184957.log`) while the user tapped G2 ON, +, −, G2 OFF and held + on remote 1 at
  30–100 cm: **rxstat syncs 0 valid 0** – not even the 40-chip SFD sync matched once. Suspects: (1) the RX
  address bit/byte order (host-emulated only, see review point 5); (2) the BLE 1M receiver may need an
  alternating 8-bit preamble right before the address (before our sync there are the last chips of
  symbol 0, `…D9`, not 0xAA/0x55); (3) an RX mechanics bug (events/polling). Next: separate these (see
  conversation plan: A→B loopback with a fake ID, diagnostic receive variants).
- **2026-12-19: Receive diagnostic for board A (tool, not yet a result).** Firmware: new commands `rxcfg`
  (radio mode BLE 1M / nRF 1M, sync on the SFD or on the preamble, 4 sync bit/byte orders = 16 variants),
  `rxraw` (168 raw bytes after each sync match to USB) and `rxstat clear`; the board's own decoder is used only
  with the SFD sync, sending still forces BLE 1M. PC tool `tools/rx_diag.py`: `listen` (live frames, board-decoded
  and PC-decoded from the raw bytes, plus counters every 3 s), `scan` (all 16 variants, 5 s each, table and
  best variant), `selftest` (PC decoder: 60/60 simulated packets with 0–24 chip errors, both syncs, both payload
  bit orders; 0 false frames from 30 noise packets). Flashed with nrfutil ("Device programmed"); the board answers
  `rxcfg`/`rxstat clear`. All PC tests pass. Waiting for the user's scan with remote 1.
- **2026-12-19: Receive scan with remote 1: 0 sync matches in all 16 variants** (ble/nrf × sfd/pre × 4 sync
  bit/byte orders, 5 s each, ON held repeatedly at 30–100 cm, 2404 MHz). Code review of the RX path found no
  bug (address registers, shorts, polling every 1 ms, nothing restarts the receiver).
- **2026-12-19: Receive path PROVEN with ordinary BLE advertising.** New command `bletest` (access address
  8E89BED6, 24-bit CRC, whitening): 30 s on channels 37/38/39 → **365 / 554 / 474 packets with correct CRC**
  from >10 devices, −43 … −92 dBm. So radio, antenna, DMA/polling and the LSB-first address-register mapping
  (BLE convention BASE0 = 0x89BED600 / PREFIX0 = 0x8E = our `addressRegs` formula) work. The zero result is
  therefore about the remote's signal: not picked up at all (unlikely: the nRF24 heard it at 1M with the address
  `C0EF5CD9C0`), inverted chip polarity on the nRF52 (not covered by the 16 variants), or the nRF52
  correlator needing a real 8-bit alternating preamble before the address – **the remote's fixed frame start
  (8× symbol 0, SFD, PHR, 383 chips) contains no `10101010`/`01010101` run at all**, neither normal nor inverted.
- **2026-12-19: More receive diagnostics.** `rxcfg … inv` (sync on the inverted chips, data inverted back; raw
  lines carry `inv`), `rssi` (level sweep 2400–2480 MHz) and `bursts` (RSSI sampled back to back ~0.9 M/s on one
  frequency, burst start/length/level). `rx_diag.py`: `scan` now 32 variants (norm/inv) at 4 s, new `bursts`
  (10 s without / 10 s with remote; counts ~1.34 ms bursts on the 8.16 ms grid; synthetic check: 80/80 remote
  bursts found among 300 random ones, 2 false grid hits in 400 random bursts), `level`, `ble`. A dry run of
  `level` without any press showed "rises" at 4 remote frequencies → the bursty background (Wi-Fi channel 1/11,
  BLE) makes 3-s level comparisons useless; `bursts` is the reliable test. Background at 2402–2404 MHz is loud
  (max −39 … −47 dBm, BLE channel 37 next door). **Background transmitter on 2407 MHz: 680 µs bursts exactly
  every 5.000 ms at ≈ −63 dBm with nobody pressing** (unknown device; not the remote: wrong length and rhythm).
- **2026-12-19: Board A DOES pick up the remote (bursts test, 2407 MHz, ON held repeatedly at 30–100 cm).**
  `logs/rxdiag-261219-191319.log`: without remote 1978 bursts ≥ −75 dBm, 7 of ~1.34 ms length, 0 on a grid;
  with remote 1281 bursts, **968 of 1250–1450 µs**, level typically −45 … −37 dBm, max −32 dBm. Burst length
  very constant **1356–1362 µs** (median 1359). → antenna, frequency and signal level are fine; the zero sync
  result is a sync/demodulation problem. **Timing discrepancy (open):** consecutive remote bursts on 2407 MHz are
  spaced **≈ 8003 µs (4×) then ≈ 7934 µs**, sometimes ≈ 8255 µs (mean ≈ 7.99 ms), not the 8.160 ms round period
  fitted from the nRF24/ESP32 timestamps; 6 slots × 1.36 ms would not even fit into 8.0 ms. Either one of the two
  time bases is off by ~2 % (nRF52: CPU cycle counter on the 64 MHz HFXO clock; ESP32 scanner: micros()), or the
  round does not visit all 6 frequencies equally, or the energy seen on 2407 includes neighbouring 2404 slots
  (33 bursts of ~2.5 ms = two merged slots?). To check before relying on the TX timing: measure the cycle
  counter against an independent clock, and run `bursts` on 2404/2442/2475.
- **2026-12-19: Scan with 32 variants (incl. inverted polarity), 2404 MHz, ON held: 0 sync matches in all.**
  With the bursts result (signal present, −45 … −32 dBm) polarity and bit/byte order are ruled out as the
  only cause. Main suspect: the nRF52 receiver does not acquire this signal (no 8-bit alternating preamble in the
  remote's frame; possibly also the remote's deviation/rate).
- **2026-12-19: Next diagnostic: short 2-byte syncs (promiscuous) on board A.** Firmware `rxcfg sync HEX`
  (2–5 bytes, time order; status/raw show `x<HEX>`). `rx_diag.py chips`: 8 settings (ble/nrf × syncs C0EF,
  3F10, 5CD9 from the remote's symbol 0, and 00AA for pure noise triggering), 4 s each without and with the
  remote; counts sync rate and the remote's 32-chip symbol words (≤ 2 errors) in the raw packets in 4 readings.
  PC check: 40/40 symbol words in a simulated packet, 0 in noise. Dry run without remote: noise triggers
  5–8/s (C0EF/3F10/5CD9) and 50–64/s (00AA), 0 symbol words → the nRF52 matches short addresses on noise
  (like the nRF24 promiscuous trick).
- **2026-12-19: Short-sync (promiscuous) test with remote 1 on 2404 MHz: the nRF52 does NOT demodulate the
  remote.** `logs/rxdiag-261219-192251.log`, `rx_diag.py chips`, 8 settings × 4 s without / with ON held:
  noise trigger rates unchanged (C0EF/3F10/5CD9 4–10/s, 00AA 50–59/s), **0 of 133 raw packets with the
  remote's 32-chip words** (also 0 in 4 readings: inverted, bit-reversed), although `C0EF` alone occurs 8× per
  frame in the preamble. RSSI at the trigger: median −97 dBm in both phases; only 5 of 118 triggers during
  pressing were strong (> −70 dBm), none containing remote data (closest 32-chip word ≥ 4 chip errors; some
  show long 1-runs). I.e. while the remote sends (−45 … −32 dBm, proven by `bursts`) the receiver practically
  never triggers and never outputs its chips. Interpretation (likely, not proven): the nRF52 RADIO
  (BLE 1M and Nordic 1M alike) acquires a packet only after a real alternating preamble, which the remote's
  frame never contains; the nRF24L01+ does not need one (it matched the remote's symbols directly).
  Sending is not affected by this (our frames carry the 8-bit hardware preamble; the lamp receives the
  remote without one). Tool fix: `scan`/`chips` now drop leftover lines of the previous setting (the first
  row of phase 2 had counted lines from the wait).
  Options: (a) keep the nRF24L01+ as the receiver in the box (it hears the remote; ESP32-S3 + nRF24 for RX,
  nRF52840 for TX); (b) no receive function (state only from our own commands); (c) definitive check with
  board B (A sends the frame with the sync only after non-alternating chips, B listens) – would need the
  second board unpacked.
- **2026-12-19: Assumptions checked against Nordic's documentation** (nRF52840 Product Specification v1.1,
  4413_417, chapter 6.20 RADIO; the v1.8 PDF on DevZone could not be downloaded; plus Nordic DevZone threads).
  - Address on air LSB first, ENDIAN does not apply to it — **confirmed**: "The ADDRESS fields are always
    transmitted and received least significant bit first on air." ENDIAN only for "S0, LENGTH, S1 and PAYLOAD".
    Base address "truncated from the least significant byte if the BALEN is less than 4". → `addressRegs` correct
    (also shown in practice by `bletest`).
  - Preamble — **confirmed**: "The PREAMBLE is one byte for MODE = Ble_1Mbit as well as all Nordic proprietary
    operating modes …", 0xAA if the first address bit is 0, else 0x55; PCNF0.PLEN = 8bit/16bit/32bitZero (802.15.4)
    /LongRange, no "none" option. Receiving: "the RADIO will be listening and possibly receiving undefined data …
    from START and until a packet with valid preamble (P) is received." → the receiver waits for a preamble; how
    strictly it checks it is **not documented**. So "needs an alternating preamble" is supported by the spec but
    not proven. DevZone (74125): matching the preamble as the address to sniff unknown access addresses on the nRF52
    gave random bytes; Nordic: "No, I don't think that's possible. It needs to be known beforehand." DevZone
    (72524): reception needs an address match; the internal blocks cannot be bypassed (no raw demodulator bits).
  - Modulation — **confirmed**: fDELTA ±170 kHz (Nrf 1 Mbps) and **±250 kHz (BLE 1 Mbps)**; the remote (O-QPSK half-sine
    at 1 Mchip/s ≙ MSK, h = 0.5) → ±250 kHz, so Ble_1Mbit is the right TX mode. MODE values 0/1/3/4/5/6/15.
  - 802.15.4 mode — **confirmed unusable for the remote**: "Chip rate in IEEE 802.15.4 mode 2000 kchip/s", 32-bit zero
    preamble, SFD detection in hardware.
  - Level — **confirmed not the problem**: sensitivity −95 dBm (BLE 1M), max input 0 dBm; the remote arrives at −45 … −32.
  - Not documented: tolerated carrier frequency offset and data-rate error of the receiver. The clock requirement
    (HFXO ±60 ppm proprietary, ±40 ppm BLE) suggests it is built for small errors; the remote's carrier offset and chip
    rate are unknown → **second open cause besides the preamble**.
  - Correction to my earlier statement: the nRF24L01+ also sends and nominally expects a preamble; it matched the
    remote's symbols in practice anyway. So "the nRF24 doesn't need one" is an observation, not a datasheet fact.
- **2026-12-19: Decision (user): receiving stays with the nRF24L01+.** The box becomes ESP32-S3 + nRF24L01+
  (receive: presses of the real remotes) + nRF52840 (send). The nRF52840 only sends.
- **2026-12-19: Send test tool `tools/send_test.py`** (interactive or one command): `on`/`off` = buttons
  "G2 ON"/"G2 OFF" (codes 05/14, group 2; other groups `on 3`), `mainon`/`mainoff` = big ON/OFF (01/09) with group
  2 selected, `code XX [G]`, `seq`, `skip N`, `!<board command>`. Sets the counter before each tap: one above the
  highest known (real remote in the logs: D2 from 2026-12-18; or the last send test, kept in
  `logs/send_test_state.json`). Caveat: the real remote was pressed many times since without any recording, so its
  current counter is unknown; if the lamp checks counters, use `skip 64` steps. Checked without sending: status,
  counter D3, parsing of the "ok sent" line. Nothing sent yet.
- **2026-12-19: 🎉 SENDING WORKS – the lamp reacts to the nRF52840.** `tools/send_test.py`, log
  `logs/send-261219-193522.log`: 14 taps "G2 OFF" (14) / "G2 ON" (05), group 2, remote 1 (2EA5), counters D3–E0
  (no `skip` needed), each `ok sent … A 17 rounds 102 frames 146 ms B 70 rounds 420 frames 602 ms` on the 6
  default frequencies at +8 dBm; the user reports the lamp reacts. → frame format, chip coding, band-dependent
  byte 11, CRC and the BLE-1M transmit method are confirmed by the lamp itself. The counter D3 was only one above
  the last recorded value (D2, 2026-12-18) although the real remote had been pressed often since → the lamp
  apparently does not demand a counter above the real remote's (not proven). Round with the nRF52 ≈ 8.6 ms
  (remote ≈ 8.0–8.16 ms) – evidently tolerated.
- **2026-12-19: Counter check by the user:** lamp switched OFF with the real remote, then ON with
  `send_test.py` → works. The real remote's counter was almost certainly past our D3–E0 (pressed many times that
  day, unrecorded) → the lamp evidently does **not** require a counter above the remote's latest one (strong
  indication, not proven: the remote's exact counter is unknown). Possible repeat filter for equal consecutive
  counters is irrelevant for us (+1 per tap). Note: `send_test.py` does not listen – the nRF52840 cannot hear the
  remote and the nRF24 was not connected; its counter comes only from the logs and its own sends.
- **2026-12-19: Decision (user): no pairing of the box.** Every lamp stays paired with its own remote; the box
  **learns a remote by listening** (nRF24) and then sends as that remote (its ID bytes 5–6 and byte 12).
  Lamp 1 ↔ remote 1 (2EA5/F8), lamp 2 ↔ remote 2 (5F29/F4). Consequences: no pairing/hold-for-pairing feature;
  the nRF52840 needs the remote ID + byte 12 per send command; the ESP32 needs a "learn remote" mode that reads
  ID (bytes 5–6) and byte 12 of an unknown remote (nRF24: anchor on the constant header `0B 29` → window bytes
  5–8; anchor on the learned ID → bytes 7–10; anchor on a known code, e.g. ON tap `01 01` → bytes 11–14 incl.
  byte 12 and the CRC as a check).
- **2026-12-19: Implementation of the learn-by-listening design (not yet tested on hardware).**
  - *nRF52840 transmitter* (flashed to board A): `send B9 [G [ID [B12]]]` sends as any remote; new
    `hold B9 G MS [ID [B12]]` copies the real hold (b9 = code ~0.3 s, then code|80 until 2.5 s, then code|C0,
    new counter per stage, then a B part with the last stage); receiving is **off by default** (`rx off` in
    status). Checked on the board: status and error answers OK; no frame sent since the change.
  - *ESP32 receiver* (`firmware/esphome/nrf24_esp.h`, `lumaro_rx.h`): nRF24 on SPI2 (CE 9, CSN 10, MOSI 11,
    SCK 12, MISO 13), 1 Mbit/s, CRC off, 32-byte payload, a FreeRTOS task reads the FIFO. Pipe addresses =
    40-chip anchors on each learned remote ID (bytes 5–6), 2 pipes, rotated every 250 ms when more than 2 remotes
    are known. A press counts after 2 equal decoded windows per (ID, counter); our own sends are filtered as echo.
  - *Learn mode* (3 steps): anchor on header `0B 29` → read ID; anchor on ID → group + code; anchor on code →
    byte 12, checked with the CRC low byte. Vote tables against wrong matches; 60 s timeout.
  - *ESPHome*: 4 lamp slots (light, learn / forget / resync buttons, learned-ID text sensor), slots and
    estimates kept in flash across restarts; slot 1 preset to remote 1 (2EA5/F8, group 2). YAML generated by
    `gen_yaml.py`; compiles (RAM 31.8 %, flash 11.3 %).
  - *Tests on the PC*: decoder equals the Python decoder on 4000/4000 recorded nRF24 packets; emulated
    end-to-end tests (reception, echo, unknown remote, hold, bit errors, 4-remote rotation, learning, timeout)
    all pass (`tools/check_frame.py`).
- **2026-12-19: Blue LED blinks ~1 Hz on board A while on USB, transmitter idle.** Firmware ruled out: `status`
  answers with the transmitter firmware (`rx off`), which drives the LED (P0.15) only during a send, and the Adafruit
  core drives no LED on its own (its variant's LEDs are P1.15/P1.10). Most likely the charge-status LED of the
  charger IC, which blinks with USB power and no battery on B+/RAW. Expected to stay dark when powered from the
  ESP32's 3V3 via RAW (no USB voltage → charger inactive); to be confirmed after wiring.
- **2026-12-19: First test of the whole box (ESP32 + nRF24 rx + nRF52840 tx over UART, nRF52840 powered via
  RAW from the ESP32's 3V3).** ESPHome flashed over USB; HA connected; the nRF52840 answers over UART.
  - Sending from HA: 40 taps + 1 hold (seq D3–F9; OFF/ON, G2 ON/OFF, colder, CDL, WW, 10/20/50/75 %, brightness +
    hold 2 s), each answered `ok`. Lamp reaction still to be confirmed by the user.
  - Receiving with the nRF24 on the ESP32: **every one of our own frames was heard** (marked as echo within
    ~15–25 ms of the `ok`), and **7 presses of the real remote 1** were decoded (brightness + / − incl. one hold
    stage, ID 2EA5, counters AB–B1). → the ESP32 receive path works on the hardware.
  - The real remote's counter was at AB–B1 while we had sent up to F9 → the remote keeps its own counter;
    whether the lamp still reacts to the remote after our higher counters is to be confirmed.
  - The remote's presses carried **group 0** (byte 8 = no group selected), so the box applied them to no lamp
    ("no lamp changed"). Open: what the lamp does with brightness ± when no group is selected, and when the
    remote's selection falls back to 0.
- **2026-12-19: HA test by the user: on/off, brightness and colour-temperature sliders work; remote presses are
  recognised.** Bug: after setting 100 % in HA, brightness − or the 75 %/50 % buttons on the remote dimmed the lamp,
  but the HA slider stayed at 100 %. Cause: the remote sent byte 8 = 00 (no group selected since no group button was
  pressed), and the box applied only presses with group 1–4. The lamp itself does follow group-0 presses → **group 0
  acts on all groups**. Fix: `apply_press_mask()` in `lumaro.h` applies group-0 presses (ON/OFF, brightness, presets,
  colour) to every slot learned from that remote; group buttons still name their own group. Tests extended; ESP32
  flashed over USB.
- **2026-12-19: Slider accuracy (user).** After the group-0 fix the slider follows the remote, but inaccurately:
  it never went below 10 %, and holds were off. New lamp facts (user): from the **10 % preset only one − tap** is left
  to the lowest level; holding +/−/warmer/colder **fades smoothly from the first moment**, whole brightness range
  ≈ 5 s, whole colour range ≈ 5–6 s (15 brightness / 20 colour taps as known since 2026-12-18). Changes:
  - Brightness scale: step 0 = lowest level (shown as 1 %), 10 % preset = step 1, 20/50/75 % presets = steps
    3/7/11 (assumed linear, to be counted), 100 % = step 15; HA % piecewise linear through the presets.
  - Holds by time: the receiver (`lumaro_rx.h`) follows one press across its stages and reports a **hold end**
    with the held time (first frame → last frame − 650 ms B tail) once no frame came for 300 ms. The box adds
    `round(time × 15 / 5000 ms)` brightness or `round(time × 20 / 5500 ms)` colour steps (minus the first stage's
    tap). Held stage frames themselves change nothing any more (was: 3 steps per stage). Our own holds
    (`ok held … hold N ms`) use the same rule.
  - Tests extended (hold end incl. echo and short hold, scale, timed holds); all pass; ESP32 flashed.
- **2026-12-19: Regressions after the scale/hold change, found with the ESP32 log, fixed.**
  - *Hold-end flood:* one remote hold gave dozens of "held 0.3 s" ends. Cause: packets are time-stamped in the
    radio task (core 0) and can be a few ms newer than the main loop's `millis()`; `now − last` in unsigned
    arithmetic wrapped and looked like "released". Fix: signed time differences, `now` taken after the packets,
    and a non-matching frame starts a new press only after a second equal frame. Regression tests added.
  - *Slider stuck at 10 %, box sends "−" after every remote "+":* the YAML set the model with a positional list
    `lumaro::Params{15, 10, 20, 5, 14, 3}`; after the new fields were added, the values landed in the wrong fields
    (10 % preset = step 20, 75 % preset = step 3, lowest level shown as 10 %). The scale was no longer monotonic,
    so step → HA value → step changed the step and the planner "corrected" each remote press. Fix: fields set by
    name from substitutions, `params_ok()` check (falls back to the defaults), round-trip test for every step.
  - HA "Brightness ± (hold 2 s)" buttons were aimed at lamp 2 ("Target lamp" select) → nothing sent; not a bug.
- **2026-12-19: Setup wizard for other users** ([tools/setup-gui](../tools/setup-gui), Rust + egui, Linux). It
  walks through the parts checklist, checks the computer (Python venv, serial group, disk space) and installs
  ESPHome 2026.12.1 into `~/.local/share/lumaro-setup`. It asks for the Wi-Fi and generates the API key and the
  fallback password. It flashes the nRF52840 by copying the built-in UF2 to the bootloader drive (refuses unless
  `INFO_UF2.TXT` names S140 6.1.1) and checks it with `dump`. It builds and uploads the ESP32 firmware with ESPHome
  and watches the ESP32's log for its IP address. Then it shows the wiring with a tick list and the Home Assistant
  steps. Firmware change for it: `default_remote_id: "0x0000"` now means "no default remote" (the wizard builds
  with `-s default_remote_id 0x0000`, so all slots start unlearned); the author's YAML keeps 2EA5, behaviour unchanged.
  Unit tests pass, and the config with the override validates with `esphome config`. Not yet tried end to end
  on a fresh board.
- **2026-12-19: RF compliance check (Germany, BNetzA Vfg. 91/2025).** 2400–2483.5 MHz: 10 mW EIRP for SRD of
  non-specific use (57a); 100 mW EIRP and 10 mW/MHz for wideband data (57c). Equipment must meet the FuAG/RED
  requirements, also when self-built. Findings:
  - **nRF24L01+PA+LNA: verified receive-only.** EN_AA = 0, CRC off, FEATURE/DYNPD = 0, no TX command
    (W_TX_PAYLOAD / W_ACK_PAYLOAD) anywhere, CONFIG only 0x00 or 0x03 (PRIM_RX), no RF24 library. After a module
    reset CONFIG = 0x08 (powered down, TX FIFO empty), so it can't transmit. An audit by another agent that reported
    failures cited `lamp_tx.cpp`, which contains no nRF24 code: its findings were wrong.
  - Fail-safes added anyway: RF_PWR = −18 dBm (`RF_SETUP` 0x01 in the box, 0x21/0x01/0x09 in the scanner), box
    channel guard 0–83, scanner sweep and channel keys limited to 0–83 (2400–2483 MHz). Receiving outside the band
    was never an emission.
  - **ESP32-S3 BLE research transmitter** (`lamp_tx.cpp`): power was settable up to +21 dBm (above 10 mW EIRP).
    Now capped at index 9 = +3 dBm (key `P` and in `applyConfig`). Default 0 dBm unchanged.
  - ESP32-S3 Wi-Fi: ESP-IDF defaults (certified module), no override. nRF52840 transmitter: still +8 dBm
    (6.3 mW) by default, which needs a range test before lowering it to 0 dBm.
  - Box and scanner compile; PC tests pass. Not yet flashed.
- **2026-12-19: Preparing the public release.** Box flashed with the RX-only fail-safes; the user confirmed that
  remote presses still arrive in Home Assistant. Third-party check of everything bundled: the transmitter UF2 links
  the Adafruit nRF52 core 1.7.0 incl. SPI and variant (LGPL-2.1), Adafruit utilities (BSD-3), TinyUSB 3.6.0 (MIT),
  FreeRTOS 10.0.1 (MIT), nrfx/MDK (BSD-3), SoftDevice API headers (Nordic 5-clause), CMSIS 5.7.0 (Apache-2.0) and
  the GCC/newlib runtime; no SoftDevice or bootloader. Notices in `THIRD_PARTY_NOTICES.md`, license texts in
  `LICENSES/`, Rust crate list in `tools/setup-gui/THIRD_PARTY_CRATES.md`. Licensing: everything of our own under MIT.
  README: disclaimer, radio regulations, how the protocol was obtained. USB serial numbers removed. Photos: only
  JFIF headers, no EXIF/GPS/XMP/ICC; PNG originals ignored.
- **2026-12-19: Pre-release audit, items 1–8.**
  - **nRF52840 transmit power:** default lowered from +8 dBm to **0 dBm (1 mW)** (`main.cpp`, `Settings::power`);
    `power 8` still allows +8 dBm (6.3 mW, below 10 mW EIRP only with ≤ 2 dBi antenna gain). UF2 rebuilt and
    copied to `tools/setup-gui/assets/transmitter.uf2` (sha256 `ef8cc311…5c4a`, identical to the build, blocks
    0x26000–0x38B00, application only). **Not yet flashed to the box; range test at 0 dBm still to do.**
  - **nRF52840 transmit frequencies:** `freqs`, `only` and `send` now refuse anything outside **2402–2480 MHz**
    (`txplan::TX_MHZ_MIN/MAX`, `txFreqOk`); the receive tools (`rssi`, `survey`, `scan`) keep 2400–2483. Host tests
    for 2401/2481/2400/2483 (rejected) and 2402/2480 (accepted).
  - **ESP32-S3 BLE research transmitter:** consistent: channel key `w` 0–36 = 2404–2478 MHz, power capped at
    index 9 (+3 dBm). `lamp_console.py` help and check corrected (was "0-15, default 11 = +9 dBm").
  - **Licensing:** notices, `LICENSES/` and the crate list are not ignored; no CC BY or 3D files left. Versions
    re-checked against the rebuild (core 1.10700.0, nordicnrf52 11.1.0, CMSIS 5.7.0, GCC 7.2.1). License
    section added to `tools/setup-gui/README.md` (a distributed binary must ship the notices, the crate list and
    the LGPL source). Notices state that each release with the UF2 carries the Adafruit_nRF52_Arduino 1.7.0
    source archive.
  - **`.gitignore`:** build output (`*.bin/elf/hex/uf2/o/a/map`, `build/`, `compile_commands.json`), Python envs,
    `.cache/`, `.claude/`, `*.heic`; exception `!tools/setup-gui/assets/transmitter.uf2`.
  - **README wording:** the remote's case was opened only to read the PCB markings; ESP32 Wi-Fi uses the ESP-IDF
    defaults of a CE-marked module.
  - **Open, for the author:** git history still has the university e-mail as author and the ESP32 USB serial in
    old commits (history rewrite prepared, not run); the ESPHome `default_remote_id` is still `0x2EA5`
    (proposal: `0x0000`).
- **2026-12-20: Can the nRF52840 be updated over the UART? Bootloader source check.** The board's bootloader is
  Adafruit_nRF52_Bootloader **0.6.0** (nice!nano build, `INFO_UF2.TXT`, see 2026-12-18), source read at tag 0.6.0
  (`42d9d9f`). Three options checked:
  - **(a) Bootloader serial DFU on the UART pins: no.** The UART driver is only compiled for the nRF52832
    (`Makefile` "UART or USB Serial", `ifeq ($(MCU_SUB_VARIANT),nrf52)`); on chips with USB the serial DFU goes
    over USB CDC only (`hci_slip.c`: `#ifdef NRF_USBD` → `tud_cdc_write_char`). The nice!nano `board.h` defines no
    UART pins.
  - **(b) Hand a new image to the bootloader for the next start: no.** Built single-bank (`dfu_single_bank.c`);
    bank 1 is only used for SoftDevice/bootloader updates, copied via MBR commands. No path installs an app from a
    staging area.
  - **(c) The app updates itself: yes.** The bootloader treats the app as valid if the first two words at 0x26000
    are not erased and `bank_0 == BANK_VALID_APP`; the CRC is skipped when `bank_0_crc == 0`
    (`bootloader.c` `bootloader_app_is_valid`), and UF2 flashing stores CRC 0 (`msc_uf2.c`, `update_status`
    zeroed). So the app can replace itself without touching the settings page (0xFF000) or the bootloader
    (0xF4000). Erasing the vector-table page first and writing it last makes an interrupted copy leave the board in
    the bootloader (UF2 drive) instead of a broken app. Double-tap reset is handled by the bootloader before it
    starts the app, so USB recovery always works. UF2 app space 0x26000–0xAD000, ours ends at 0x38B00: room for a
    staging copy. Our app drives the RADIO directly, so the SoftDevice is off and NVMC can be used directly (to be
    confirmed at runtime). Still to check on the board: the settings page really holds `bank_0 = 1`, CRC 0.
  - Plan written to `docs/roadmap.md`: phase 1 UART update, phase 2 Home Assistant button / update entity, phase 3
    GitHub releases fetched by Home Assistant (the ESP32 never contacts GitHub).
- **2026-12-20: Security audit fixes (#1–#16), firmware 2.0.0 for both boards.** A firmware audit (ASan/UBSan fuzzing of both parsers, source review of ESPHome 2026.12.1 and the Adafruit bootloader) found 16 points; all are fixed in 2.0.0 (see CHANGELOG.md). Findings worth keeping:
  - **OTA (#1):** in ESPHome 2026.12.1 a bare `ota: - platform: esphome` only *offers* encryption
    ("offered, plaintext accepted", `ota_esphome.cpp`); only `encryption:` defines
    `USE_OTA_ENCRYPTION_REQUIRED` (`ota/__init__.py` `to_code`). Now `encryption: {}` (inherits the
    api key). Checked in the build: `defines.h` has `USE_OTA_ENCRYPTION_REQUIRED`, the ELF contains
    "Client does not support encryption" and no "plaintext accepted".
  - **Captive portal (#2):** it auto-loads `ota.web_server` (plain `/update`). Removed. Without it
    ESPHome warns that the AP is "not usable for configuration or monitoring"; the AP would still
    have served the encrypted API/OTA at 192.168.4.1, but it was removed as well (decision: Wi-Fi
    recovery over USB only, zero build warnings). The template still stops the build: its
    `api_encryption_key` placeholder fails "Invalid key format".
  - **Air time (#3):** longest legitimate commands: tap 140 + 600 ms (console maximum 3000 + 3000
    ms); hold 10 000 ms + 600 ms B = 10.6 s; planner worst case 17 taps per lamp (PC simulation),
    4 lamps = 68 taps ≈ 51 s on air in ≈ 61 s. ESP-paced continuous taps = 82 % duty, so no 60 s
    budget below ~59 s would let every legitimate case through; hence 300 s per 600 s on the
    nRF52840, plus 11 s per command, plus a 40 % token bucket on the ESP32 for buttons/actions.
  - **Counter offset (#6):** counters are now synced to flash after each burst (at most every 5 s)
    and `seq_boot_offset` is 32 (was 2), so a power cut cannot make the box reuse a counter it already
    sent. Trade-off: it is **not known** whether the lamp checks counters. If it does, the original
    remote may be ignored for up to 32 presses after a bridge reboot. To be verified in the lamp test.
  - **Watchdog vs. bootloader (#7):** nRF52840 WDT: started by TASKS_START, no stop task, its
    configuration locked until a reset; CONFIG.SLEEP / HALT choose run or pause while sleeping /
    halted (Nordic PS, WDT chapter). The Adafruit nRF52 bootloader 0.6.0 (`bootloader.c`
    `wait_for_events()`) reloads all 8 RR registers whenever `nrf_wdt_started()`, with the comment
    "WDT cannot be disabled once started. It even last through NVIC soft reset". So whichever reset
    types stop the WDT, the bootloader keeps feeding it in its DFU loop: double-tap reset and the
    UF2 drive work with the WDT running (to be confirmed on the board, 60 s with the drive open).
    Startup paths before that loop are short (`DFU_DBL_RESET_DELAY`, USB init). The application
    feeds it from the first line of `setup()` (the 3 s wait for USB included). Chosen: 4 s, run while
    sleeping, pause while halted by a debugger. The reset-behaviour table of the PS could not be
    fetched (page too large); not needed for this conclusion.
  - **SoftDevice (#16):** the info block at 0x3000 (magic 0x51B1E5DB at +4, size at +8): S140 6.1.1
    reports size 0x26000 = our application start (selftest, 2026-12-19). The firmware now compares
    the size with its own vector table address.
  - Fuzzing after the fixes: command parser 150 s / 4.4 M inputs, ESP logic (incl. the new queue and
    answer parsing) 101 s / 13.8 M inputs, ASan + UBSan, no findings.
- **2026-12-20: nRF52840 transmitter 2.1.0: firmware update over the UART (nRF52840 side).** Built as
  planned in the OTA entry above (the application updates itself; the bootloader is not touched):
  - Commands `fw info | begin SIZE CRC32 VERSION | data OFFSET HEX CRC16 | end | install | abort`
    (`src/fwupdate.h`), stop and wait: every 64-byte chunk is answered before the next. Needed because
    the Arduino core's UART receive buffer is only 64 bytes (`RingBuffer.h` `SERIAL_BUFFER_SIZE`) and
    the CPU stalls ~85 ms per page erase. A data line is at most 150 characters (limit 159).
  - Staging area 0x80000–0xDA000 (images up to 360 KB; below the Arduino file system at 0xED000).
    Running image: 0x26000–0x3A0AC (`__etext` + `.data`).
  - `fw end` checks CRC-32, the vector table (initial SP in RAM, reset handler inside the image) and an
    image descriptor that every build now carries (magic "LMTX"/"IMG1", board `promicro-nrf52840`,
    version, power cap, UART and update protocol). An image with a higher power cap than the
    running one is refused (raising the cap needs USB).
  - `fw install` refuses unless the bootloader settings (0xFF000) say bank_0 = 0x0001 and
    bank_0_crc = 0, the SoftDevice is disabled (`sd_softdevice_is_enabled`) and UICR 0x10001014 =
    0xF4000. With a CRC set, the bootloader would recompute it over `bank_0_size` and reject the copy.
  - The copy (`copyImage`, a template so the PC test runs the same code) runs from RAM
    (`.data.fwinstall`), interrupts off, watchdog fed after every page: erase the vector-table page,
    erase + write the other pages, write page 0 except its first two words, then the reset vector,
    then the stack pointer, then `SYSRESETREQ`. Checked in the disassembly: 173 instructions at
    0x2000611c, no calls, no branches out, its constants (WDT, NVMC, SCB) next to it in RAM.
  - PC test: power cut after each of the 2276 flash operations of a 3-page copy: 1 × old firmware,
    2274 × no application (bootloader stays in USB mode), 1 × new firmware, 1 × the ~41 µs window
    between the last two word writes (one of the two first words written: the bootloader would start
    a broken image; double-tap reset still recovers, it is handled before the application check).
  - Fuzzing (ASan + UBSan, 151 s each): the `fw` commands on a simulated flash (371 k runs, traps on
    writes outside the staging area, any change of the application area, an install of anything but
    the verified image) and the command line reader with the new path (2.0 M runs): no findings.
  - UF2 rebuilt twice from clean: SHA-256 `0a95b62e…cb18`, identical. `tools/nrf_uart_update.py
    --check` reads the descriptor from the UF2; the 2.0.0 UF2 has none and is refused.
  - **On the board (2026-12-20):** the double-tap into the UF2 bootloader worked with the 2.0.0
    watchdog running. 2.1.0 flashed over USB (UF2 `0a95b62e…`). `ver` = `fw 2.1.0 proto 2 …
    softdevice ok fwupdate 1`; `fw info` = `app 26000-3B49C … bl F4000 settings 0001/0000 sd off
    state idle: ok`. This confirms the three assumptions of the OTA notes on the real board:
    bootloader settings bank_0 = 0x0001 with CRC 0, SoftDevice disabled at runtime, bootloader at
    0xF4000. `power 8` refused.
  - **Update over the serial line on the board (USB serial, same commands as on the UART):**
    1st run: the tool did not recognise `next C0` (the firmware answers in upper-case hex, the tool
    compared lower case), retried chunk 0x80 five times and sent `fw abort`; the board stayed on its
    old firmware, idle and ready (`fw info … state idle: ok`), so an aborted transfer was tested as
    well. Tool fixed (parses the number). 2nd run: 2.1.0 reinstalled onto itself: 87 296 bytes, 1364
    chunks, 0 repeated, `fw end` verified (CRC-32 A122B5F4), `fw install` copied from RAM, the board
    restarted and answered `ver` with `fw 2.1.0 … fwupdate 1`. The transfer took 138 s because the
    tool's read waited for its 0.1 s timeout on every answer; fixed (reads what has arrived): round
    trip now ~15 ms, about 20 s for the whole image over USB. Over the 115 200 baud UART, a 150-character
    line takes ~13 ms, so the ESP32 should manage the image in roughly 30 s. Still to do: the ESP32 side
    (roadmap phase 1, step 4).
- **2026-12-20: ESP32 bridge 2.1.0: the ESP32 installs the transmitter firmware over the UART (roadmap
  phase 1, step 4).** Decisions (user): the image is built into the ESP32 firmware; the ESP32 installs
  it automatically only when it is newer than the running transmitter firmware; reinstalls and
  downgrades only from Home Assistant, never automatically; no signing for now; the API key (Noise PSK,
  also required for OTA since 2.0.0) is accepted as the only protection: physical access to the box
  allows flashing anyway.
  - `gen_yaml.py` turns `tools/setup-gui/assets/transmitter.uf2` into `nrf_image.h` (byte array,
    version, board, power cap, protocols from the image descriptor, CRC-32), reading the UF2 with the
    same code as `tools/nrf_uart_update.py`. `tx_update.h` refuses to compile an image with another
    UART protocol than the ESP32's (`static_assert`). Checked in the built `firmware.ota.bin`: the
    87 296-byte image is in it (offset 0x13380). Flash use 11.4 %, RAM unchanged.
  - Update state machine `txupd::Updater` (no ESPHome ids, PC-tested): `ver` → checks (`fwupdate 1`,
    UART protocol of the image, size, power cap not above the transmitter's) → `fw info` (`: ok`, board,
    `max`, `chunk`) → `fw begin` (answer timeout 2 s + 0.2 s per page for the erase) → `fw data` stop and
    wait, 64 bytes per line (≤ 150 characters, lower-case hex), up to 5 sends per chunk; answers to
    other offsets are ignored, so a late answer after a resend cannot skip or double a chunk → `fw end`
    → `fw install` → wait for the banner (copy + the transmitter's 3 s USB wait), then `ver` every 3 s,
    up to 30 s after the copy; success only if the reported version equals the built-in one.
  - Decisions at every `ver`: equal → nothing; built-in newer → install (at most 3 automatic attempts
    per ESP32 start, 30 s apart); transmitter newer → kept, protocol checked; no `fwupdate` (2.0.0) →
    "install over USB once"; unreadable version → nothing. Versions compared numerically
    (MAJOR.MINOR.PATCH, pre-release below release, build metadata ignored).
  - Home Assistant: switch **Allow transmitter update** (off at start, off again after 2 min or after the
    press) and button **Install built-in transmitter firmware**; text sensor **Transmitter update**,
    sensor **Transmitter update progress** (steps of 5 %). Lamp commands: the queue is allowed to empty
    first (up to 120 s), then nothing is sent; buttons/actions are refused and logged, the planner waits.
  - Speed: ESPHome sleeps until the next scheduled event, so a script that loops "read, tick, delay
    2 ms" while the update runs gives ~2 ms reaction without blocking the main loop; otherwise the UART
    is still read every 20 ms. Simulated at 115 200 baud: 82 KB in 26.7 s, so ~28 s for the real image.
  - PC test `firmware/esphome/test/tx_update_test.cpp`: the ESP32 side against the transmitter's own
    `fwupdate.cpp` on the simulated flash, with main.cpp's line handling (checksum, 159-character limit,
    lower-casing) and the flash erase stall. Passes: automatic update, next start "up to date", the
    real built-in image reinstalled (it passes the transmitter's vector-table and descriptor checks),
    every 37th line damaged (13 resends), every 53rd answer lost (9), every 41st answer 2.6 s late
    (11), all three together (36); blocked bootloader (3 attempts, then none, manual still possible);
    higher power cap and other protocol refused before anything is erased; reset mid-transfer (old
    firmware keeps running, attempt 2 succeeds); dead or wrong version after the install; busy queue;
    no answer at all. `check_frame.py` also checks that `lumaro-bridge.yaml` and `nrf_image.h` are up to
    date (`gen_yaml.py --check`).
  - Fuzzing (ASan + UBSan): the updater with random transmitter lines, `ver` lines, ticks (time wraps)
    and manual starts, 4.4 M + 1.4 M runs (a seed with a complete update), invariants: only `ver`,
    `fw info|begin|data|end|install|abort` are ever sent, every line ≤ 159 characters: no findings.
    Found by review before that: `substr` past the end of a bare `err fw:` line would have thrown (an
    abort on the ESP32); fixed.
  - **On the hardware (2026-12-20):** ESP32 flashed with bridge 2.1.0 over USB (hash verified). Boot log:
    `nRF52840 firmware 2.1.0, UART protocol 2`, `transmitter 2.1.0 = built-in 2.1.0: up to date` (no
    automatic install, as intended). Manual reinstall from Home Assistant (switch on, button) over the
    real UART with the Pro Micro wired: it ran through and the transmitter came back on 2.1.0 (user).
    Lamp on/off from Home Assistant during the update did nothing (commands paused, as intended);
    afterwards on/off worked normally.
