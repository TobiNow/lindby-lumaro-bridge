# nRF52840 transmitter

Sends Lindby Lumaro remote frames from a Pro Micro nRF52840 (nice!nano clone), controlled over
USB serial. It never sends on its own. While it isn't sending, it receives: every new frame of
an original remote is reported as one `rx ...` line.

How it sends a tap (see [docs/protocol.md](../../docs/protocol.md)):

- RADIO in BLE 1 Mbit mode (GFSK, h = 0.5), no whitening, no CRC, driven directly (no SoftDevice).
- One frame = 172 chip bytes: the first 4 are the radio's address field, the other 168 the payload,
  so on air there is just the 8-bit hardware preamble before the remote's own preamble.
- Each frame goes out on all configured frequencies in turn, back to back (default 2404, 2407,
  2442, 2445, 2472, 2475 MHz), type A for 140 ms, then type B for 600 ms. The counter goes up by
  one per command.

## Build

```
cd firmware/nrf52840-transmitter
pio run
```

Output in `.pio/build/promicro_nrf52840/`: `firmware.zip` (serial DFU) and `firmware.uf2`
(drag and drop).

## Flash

Option A, USB drive: tap RST to GND twice quickly. A drive (e.g. `NICENANO`) appears; copy
`firmware.uf2` onto it. The board restarts by itself.

Option B, PlatformIO: `pio run -t upload` (adafruit-nrfutil over the USB serial port).

The build uses the Adafruit Feather nRF52840 board definition (same chip, same bootloader
layout: application at 0x26000 after SoftDevice S140 6.1.1). This is the layout of the
nice!nano bootloader these boards ship with. Check before the first flash: the drive's
`INFO_UF2.TXT` should name `SoftDevice: S140 6.1.1`.

## Console

115200 baud, one command per line; every answer is one line starting with `ok` or `err`.

| Command | Meaning |
|---|---|
| `on [G]` / `off [G]` | ON (01) / OFF (09), group G 0–4 (default: `group`) |
| `gon G` / `goff G` | group button ON / OFF, G 1–4 |
| `send B9 [G]` | any byte-9 value in hex, e.g. `send 14 2` = G2 OFF |
| `seq [N]` | show / set the next counter (hex) |
| `group G` | default group |
| `id XXXX [B12]` | remote ID and byte 12, e.g. `id 2EA5 F8` (remote 1, default) |
| `power DBM` | 8 7 6 5 4 3 2 0 −4 −8 −12 −16 −20 −40 (default 8) |
| `freqs [M,M,…]` | frequency list in MHz (2400–2483, max. 8) |
| `ams N` / `bms N` | length of the A / B part in ms |
| `dump [B9] [G]` | print MAC and chip bytes, nothing is sent |
| `rx on` / `rx off` | receiving (default on) |
| `rxfreq M` | receive frequency in MHz (default 2404) |
| `rxstat` | counters: sync matches, valid frames, printed frames |
| `status` / `help` | |

Example answer: `ok sent seq 7A group 2 code 14  A 17 rounds 102 frames 141 ms  B 70 rounds …  round 8550 us`.

Received frames: `rx id 2EA5 seq 79 group 2 code 05 b10 05 b12 F8 rssi -61`, one line per new
ID/counter/group/code (the repeats of one tap are not printed). How it receives: the radio syncs
on the SFD (symbol 7 + 8 chips of symbol A, 40 chips as a 5-byte address) and takes the next
131 bytes; each 32-chip block is matched to the nearest symbol (up to 4 wrong chips, last chip
ignored), then PHR and CRC must be right.

For testing with the nRF24 listening at the same time, use `tools/bridge_console.py`.

## Tests

`python3 tools/check_frame.py` (from the repository root) builds `src/lumaro_frame.cpp` for the PC
and compares it with the independent Python version `tools/lumaro_frame.py`, plus one frame that
was received from our earlier transmitter. It also runs a receive self test on 2000 random frames:
the sync must not occur before its real position (at any bit offset), frames with up to 3 wrong
chips per symbol must decode, and a frame with a corrupted byte must fail the CRC.
