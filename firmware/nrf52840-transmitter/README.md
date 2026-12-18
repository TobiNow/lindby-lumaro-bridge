# nRF52840 transmitter

Sends Lindby Lumaro remote frames from a Pro Micro nRF52840 (nice!nano clone), controlled over
USB serial or the UART from the ESP32. It never sends on its own. While it isn't sending, it
receives: every new frame of an original remote is reported as one `rx ...` line.

How it sends a tap (see [docs/protocol.md](../../docs/protocol.md)):

- RADIO in BLE 1 Mbit mode (GFSK, h = 0.5), no whitening, no CRC, driven directly (no SoftDevice).
  This is the only transmit mode (the chip's 802.15.4 mode runs at twice the remote's chip rate).
- One frame = 172 chip bytes with the remote's 8-symbol preamble (`pre` changes it): the first 4
  are the radio's address field, the rest the payload, so on air there is just the 8-bit hardware
  preamble before the remote's own preamble.
- **Byte 11 depends on the band** (K = 0x56 for 2404/2407, 0x7C for 2442/2445, 0x9A for
  2472/2475 MHz). For every tap one frame per distinct K is built (3 buffers for the default list);
  each frequency slot points to its band's buffer.
- Each tap goes out on all frequencies in use, in turn, back to back, type A for 140 ms, then
  type B for 600 ms. The counter goes up by one per command.
- Timing differs from the remote and that is expected: the nRF52840 needs ~40 µs (fast ramp-up)
  per frequency change, the remote ~16 µs, so a round of 6 takes about 8.6 ms instead of 8.16 ms.
  Each `ok sent` line reports the measured ramp, frame and slot times.

## Build

```
cd firmware/nrf52840-transmitter
pio run
```

Output in `.pio/build/promicro_nrf52840/`: `firmware.zip` (serial DFU) and `firmware.uf2`
(drag and drop).

## Flash

**On a new board, flash [../nrf52840-selftest](../nrf52840-selftest) first** and check its report.

Option A, USB drive: tap RST to GND twice quickly. A drive (e.g. `NICENANO`) appears; copy
`firmware.uf2` onto it. The board restarts by itself.

Option B, PlatformIO: `pio run -t upload` (adafruit-nrfutil over the USB serial port).

The build uses the Adafruit Feather nRF52840 board definition (same chip, same bootloader
layout: application at 0x26000 after SoftDevice S140 6.1.1). This is the layout of the
nice!nano bootloader these boards ship with. Check before the first flash: the drive's
`INFO_UF2.TXT` should name `SoftDevice: S140 6.1.1`. With S140 7.x the application must start at
0x27000 (needs a linker-script change, not done). Without any SoftDevice this build crashes at
boot (the Arduino core calls into the SoftDevice).

## Console

115200 baud, one command per line, on USB serial or on the UART to the ESP32 (TX = 006 / P0.06,
RX = 008 / P0.08). Answers and `rx` lines go to both. Every answer is one line starting with
`ok` or `err`. Numbers are hex for codes, counter, ID and K; decimal for MHz, ms, dBm, seconds.

| Command | Meaning |
|---|---|
| `on [G]` / `off [G]` | ON (01) / OFF (09), group G 0–4 (default: `group`) |
| `gon G` / `goff G` | group button ON / OFF, G 1–4 |
| `send B9 [G]` | any byte-9 value in hex, e.g. `send 14 2` = G2 OFF |
| `seq [N]` | show / set the next counter (hex) |
| `group G` | default group |
| `id XXXX [B12]` | remote ID and byte 12, e.g. `id 2EA5 F8` (remote 1, default) |
| `power DBM` | 8 7 6 5 4 3 2 0 −4 −8 −12 −16 −20 −40 (default 8) |
| `freqs` | show the list (`2404:56,2407:56,…`) and the subset in use |
| `freqs M[:K] …` | set the list (max. 8, MHz 2400–2483) with the checksum constant K per entry; without `:K` the band default (else 0x52 + MHz − 2400). Example: `freqs 2404 2407:7C`. All entries are used |
| `freqs default` | the measured six with their K |
| `only M …` / `only all` | transmit on this subset of the list only, e.g. `only 2404` or `only 2407 2445 2475` |
| `pre N` | preamble length in symbols, 1–24 (remote: 8) |
| `ams N` / `bms N` | length of the A / B part in ms |
| `dump [B9] [G]` | print MAC and chip bytes for each band in use, nothing is sent |
| `rx on` / `rx off` | receiving (default on) |
| `rxfreq M` | receive frequency in MHz (default 2404) |
| `rxstat` | counters: sync matches, valid frames, printed frames |
| `survey [S] [M\|A-B …]` | receive survey for S seconds (default 30): hops over the frequencies (default 2401–2411, 2439–2449, 2469–2479), 100 ms each, counts per frequency, then prints a table |
| `survey stop` | end early and print the table |
| `status` / `help` | |

Example answer:
```
ok sent seq 7A group 2 code 14  A 16 rounds 96 frames 142 ms  B 69 rounds 414 frames 600 ms  round 8701 us
  6 freqs 3 bands  timing us min/avg/max:  A ramp 40/40/41 frame 1431/1431/1432 slot 1436/1450/1460  B ...
```
(one line; the numbers here are only an illustration, real ones come from the board).
`ramp` = TXEN → READY, `frame` = TXEN → DISABLED, `slot` = start of one frame → start of the next.

Received frames: `rx id 2EA5 seq 79 group 2 code 05 b10 05 b12 F8 rssi -61 k 56 mhz 2404`, one line
per new ID/counter/group/code (the repeats of one tap are not printed). `k` is the checksum
constant of the received frame, i.e. the band it was sent for. How it receives: the radio syncs on
the SFD (symbol 7 + 8 chips of symbol A, 40 chips as a 5-byte address) and takes the next 131
bytes; each 32-chip block is matched to the nearest symbol (up to 4 wrong chips, last chip
ignored), then PHR and CRC must be right.

Survey table (one line per frequency that had any sync match):
```
survey 2404 MHz frames 118 syncs 121 rssi -52/-47/-41 k 56:118
ok survey done 30 s, 33 frequencies, dwell 100 ms, 7 with syncs, 512 frames (rssi min/avg/max dBm; ...)
```
A real carrier should show its highest RSSI at its own centre; an image appears weaker. `k` shows
which band a frame was built for, also when it is heard on another frequency.

For testing with the nRF24 listening at the same time, use `tools/bridge_console.py`.

## Tests

`python3 tools/check_frame.py` (from the repository root) builds `src/lumaro_frame.cpp` and
`src/txplan.cpp` for the PC:

- 144 frames (3 remotes × 6 cases × K 56/7C/9A/00/FF, preamble 1/8/16/24) compared with the
  independent Python version `tools/lumaro_frame.py`;
- receive self test on 2000 random frames (all bands): the sync must not occur before its real
  position, frames with up to 3 wrong chips per symbol must decode (and give back their K), a frame
  with a corrupted byte must fail the CRC;
- the captured frame (remote 1, seq 60, C1 01) must give byte 11 = 51 / 77 / 95 on the three bands;
- frequency list, K mapping, subset and survey-list parsing (`txplan`);
- the captured remote frames in `tools/testdata/captured_frames.json` (see `tools/capture_frames.py`).
