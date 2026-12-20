# nRF52840 transmitter

Sends Lindby Lumaro remote frames from a Pro Micro nRF52840 (nice!nano clone), controlled over
USB serial or the UART from the ESP32. It never sends on its own. It can send as any remote
(ID and byte 12 per command), so the ESP32 sends as the remote each lamp is paired with.

**Receiving is off by default.** The nRF52840 cannot receive the remote (no BLE-style alternating
preamble; all tests in [docs/research-log.md](../../docs/research-log.md)), so in the Home Assistant
box the nRF24L01+ on the ESP32 does that. The receive commands below are kept for diagnostics.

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
- A **hold** copies the remote: byte 9 = code for 0.3 s, then code|80 until 2.5 s, then code|C0
  until the end, each stage with the next counter, then the B part with the last stage. The lamp
  fades while it receives the hold (whole brightness range ≈ 5 s).
- Timing differs from the remote and that is expected: the nRF52840 needs ~40 µs (fast ramp-up)
  per frequency change, the remote ~16 µs, so a round of 6 takes about 8.6 ms instead of 8.16 ms.
  Each `ok sent` line reports the measured ramp, frame and slot times.

## Build

```
cd firmware/nrf52840-transmitter
pio run
```

Output in `.pio/build/promicro_nrf52840/`: `firmware.zip` (serial DFU) and `firmware.uf2`
(drag and drop). The platform, framework and compiler versions are pinned in `platformio.ini`, so
the same source gives the same UF2 (the setup wizard bundles it as
`tools/setup-gui/assets/transmitter.uf2`; its SHA-256 is in [CHANGELOG.md](../../CHANGELOG.md)).
Our sources build with `-Wall -Wextra` and no warnings.

### Power cap

The firmware refuses any TX power above **0 dBm** (`power` can only go lower), over USB and the
UART alike; it is also the power after every start. The cap is set when the firmware is built.
To change it, add a line to `platformio.ini` under `[env:promicro_nrf52840]` and build again:

```
build_flags = -DLUMARO_TX_POWER_CAP_DBM=4
```

The value must be one of the chip's steps (8 7 6 5 4 3 2 0 −4 …). **You are responsible for
staying within your local radio limits** (Germany/EU: 10 mW EIRP including the antenna gain, see
[Radio regulations](../../README.md#radio-regulations)).

### Limits and safety checks

- **Air time per command:** at most 11 s (the longest legitimate command is a 10 s hold plus the
  0.6 s B part). A command that would take longer (e.g. after `bms 3000`) is refused with
  `err airtime`, nothing is sent.
- **Air-time budget:** all commands together get 300 s of air time in any 600 s (sliding window,
  ten-second steps). A command that does not fit is refused **before** anything is sent:
  `err busy [seq S] retry N ms` (N = when it will fit). The ESP32 then waits and sends it again.
  For scale: the longest planner run (all 4 lamps from one end of both scales to the other) is
  about 51 s on air, a 10 s hold 10.6 s.
- **Lines:** longer than 159 characters are refused as a whole (`err line too long`). A line may
  end in `*XX`, the XOR of all bytes before the `*` in hex; a wrong one gives `err checksum`.
  Numbers must be plain digits (no `0x`, `+` or spaces).
- **Watchdog:** about 4 s, fed in the main loop, in every transmit round and in the long receive
  diagnostics; every wait for the radio has a timeout. If the radio does not respond, it is reset
  and the command answers `err radio timeout`. The watchdog cannot be stopped once it runs and it
  survives a soft reset, but the UF2 bootloader feeds it (Adafruit nRF52 bootloader,
  `wait_for_events()`), so double-tap reset and the USB drive keep working.
- **SoftDevice check:** this build starts at 0x26000, right after SoftDevice S140 6.x. At start
  the firmware reads the SoftDevice's info block; if there is none or it ends somewhere else
  (e.g. S140 7.x ends at 0x27000), it sends **nothing** and every transmit command answers
  `err softdevice: ...` (also shown at start and in `status`). Flash a bootloader with S140 6.1.1
  or change the linker script.

## Flash

**On a new board, flash [../nrf52840-selftest](../nrf52840-selftest) first** and check its report.

Option A, USB drive: tap RST to GND twice quickly. A drive (e.g. `NICENANO`) appears; copy
`firmware.uf2` onto it. The board restarts by itself.

Option B, PlatformIO: `pio run -t upload` (adafruit-nrfutil over the USB serial port).

Option C, over the serial line (firmware 2.1.0 or later already on the board): see
[Update over the UART](#update-over-the-uart). The board can stay wired to the ESP32.

The build uses the Adafruit Feather nRF52840 board definition (same chip, same bootloader
layout: application at 0x26000 after SoftDevice S140 6.1.1). This is the layout of the
nice!nano bootloader these boards ship with. Check before the first flash: the drive's
`INFO_UF2.TXT` should name `SoftDevice: S140 6.1.1`. With S140 7.x the application must start at
0x27000 (needs a linker-script change, not done). Without any SoftDevice this build crashes at
boot (the Arduino core calls into the SoftDevice).

## Update over the UART

From 2.1.0 the firmware can replace itself over its serial line, so later updates don't need the
USB cable (and the board can stay wired to the ESP32). Install 2.1.0 once over USB; every later
version can then come over the UART. The UF2 bootloader can't do this itself (no serial DFU on the
UART pins, no "install on next start"; see the research log, 2026-12-20), so the application does
it ([src/fwupdate.h](src/fwupdate.h)):

1. `fw begin SIZE CRC32 VERSION` erases a staging area at 0x80000, above the running firmware
   (images up to 360 KB; about 0.1 s per 4 KB page before the answer comes).
2. `fw data OFFSET HEX CRC16` writes 64 bytes at a time. Each chunk is answered
   (`ok fw data OFFSET next N`) before the next one is sent; a corrupt or lost chunk is sent again.
3. `fw end` checks the whole image: size, CRC-32, vector table and the image descriptor that every
   update-capable build carries (board, version = the one from `fw begin`, a TX power cap not
   higher than the running one's).
4. `fw install` copies it over the firmware and restarts. The copy runs from RAM with interrupts
   off and feeds the watchdog after every page. The page with the vector table is erased first and
   written last, so after an interruption (power cut) the bootloader finds no application and
   stays in its USB mode: recover with the UF2 drive as in [Flash](#flash).

All lines except `fw info` and `fw abort` need the `*XX` checksum. While an update is open, sending
is refused (`err fw update open`); after 30 s without an `fw` command it is aborted. `fw install`
refuses unless the bootloader settings say "valid application, no CRC" (what UF2 flashing leaves)
and the SoftDevice is off; `fw info` shows both. Until the new image has been checked, the running
firmware is not touched: a failed or interrupted transfer changes nothing.

From a PC (the board's USB port or any serial line to it):
```
python3 tools/nrf_uart_update.py /dev/serial/by-id/usb-Adafruit_Feather_nRF52840_Express_…-if00 \
    tools/setup-gui/assets/transmitter.uf2
python3 tools/nrf_uart_update.py --check tools/setup-gui/assets/transmitter.uf2   # only show the image
```
It needs pyserial (`pip install pyserial`; the Python of PlatformIO or ESPHome has it).

From the ESP32 (bridge 2.1.0 or later): the ESP32 firmware carries this firmware and installs it by
itself when the transmitter runs an older version; reinstalls from Home Assistant. See
[Transmitter firmware update](../esphome/README.md#transmitter-firmware-update).

Not protected against: anyone who can write to the UART (physical access to the box, or a
compromised ESP32) can install a firmware with a valid descriptor. The ESP32 itself only takes
encrypted, key-protected updates.

## Console

115200 baud, one command per line, on USB serial or on the UART to the ESP32 (TX = 006 / P0.06,
RX = 008 / P0.08). Answers and `rx` lines go to both. If a program keeps the USB port open
without reading it, USB output is dropped instead of blocking, so the UART answers to the ESP32
are never delayed. Every answer is one line starting with
`ok` or `err`. Numbers are hex for codes, counter, ID and K; decimal for MHz, ms, dBm, seconds.

| Command | Meaning |
|---|---|
| `on [G]` / `off [G]` | ON (01) / OFF (09), group G 0–4 (default: `group`) |
| `gon G` / `goff G` | group button ON / OFF, G 1–4 |
| `send B9 [G [ID [B12]]]` | one tap of any byte-9 value in hex, e.g. `send 14 2` = G2 OFF; optionally as remote ID with byte 12 for this command only, e.g. `send 05 2 5F29 F4` (default: `id`) |
| `send B9 G ID B12 SEQ*XX` | the ESP32's form: the same, with the counter for this press and the line checksum (required for this form). Errors then carry `seq SEQ`, e.g. `err busy seq 7B retry 12000 ms …` |
| `hold B9 G MS [ID [B12]]` | hold a button for MS ms (decimal 100–10000), e.g. `hold 18 2 2000` = brightness − for 2 s. Answer `ok held seq S1-S2 group G code C id … b12 … hold MS ms …` |
| `hold B9 G MS ID B12 SEQ*XX` | the ESP32's form of `hold` (as `send`) |
| `seq [N]` | show / set the next counter (hex) |
| `group G` | default group |
| `id XXXX [B12]` | remote ID and byte 12, e.g. `id 2EA5 F8` (remote 1, default) |
| `power DBM` | 0 −4 −8 −12 −16 −20 −40 (default and cap 0 dBm = 1 mW; the cap is set at build time, see [Power cap](#power-cap)) |
| `freqs` | show the list (`2404:56,2407:56,…`) and the subset in use |
| `freqs M[:K] …` | set the list (max. 8, MHz 2402–2480; anything outside is refused) with the checksum constant K per entry; without `:K` the band default (else 0x52 + MHz − 2400). Example: `freqs 2404 2407:7C`. All entries are used |
| `freqs default` | the measured six with their K |
| `only M …` / `only all` | transmit on this subset of the list only, e.g. `only 2404` or `only 2407 2445 2475` |
| `pre N` | preamble length in symbols, 1–24 (remote: 8) |
| `ams N` / `bms N` | length of the A / B part in ms |
| `dump [B9] [G]` | print MAC and chip bytes for each band in use, nothing is sent |
| `rx on` / `rx off` | receiving (default **off**, diagnostics only) |
| `rxfreq M` | receive frequency in MHz (default 2404) |
| `rxstat [clear]` | counters: sync matches, valid frames, printed frames, receive variant; `clear` resets them |
| `rxcfg [ble\|nrf] [sfd\|pre] [0-3] [norm\|inv]` | diagnostic receive variant: radio mode BLE 1M or nRF 1M; sync on symbol 7 + SFD (normal) or on the preamble (symbol 0); bit 0 of the number = bit-reverse each sync byte, bit 1 = reverse the sync byte order. `inv` syncs on the inverted chips (polarity check; data are inverted back). Default `ble sfd 0 norm`. Sending always uses BLE 1M |
| `rxraw on\|off` | print every sync match as `raw mhz M rssi R cfg … <168 bytes hex>` (USB only, at most 5 lines/s); read by `tools/rx_diag.py` |
| `rssi [S] [M\|A-B …]` | signal level for S s (default 10) over 2400–2480 MHz, 9 ms per frequency and pass: `rssi M max X mean Y hot N` (hot = samples ≥ −70 dBm). Bursty Wi-Fi/BLE background makes short comparisons unreliable – prefer `bursts` |
| `bursts [S] [M] [dBm]` | energy bursts on one frequency (default 10 s, 2407 MHz, ≥ −75 dBm), RSSI sampled back to back (~0.9 M samples/s): `burst <start µs> <length µs> <max dBm>`. The remote's fingerprint: ~1340 µs bursts on an 8160 µs grid. Independent of any sync pattern |
| `bletest [S] [37\|38\|39]` | receives ordinary BLE advertising (standard access address, CRC, whitening) for S s (default 10, channel 37): proves the receive path; up to 8 `ble addr …` lines and the CRC ok / error counts |
| `survey [S] [M\|A-B …]` | receive survey for S seconds (default 30): hops over the frequencies (default 2401–2411, 2439–2449, 2469–2479), 100 ms each, counts per frequency, then prints a table |
| `survey stop` | end early and print the table |
| `status` / `help` | `status` also shows the cap, the air time used in the window and a SoftDevice mismatch |
| `ver` | `ok ver fw 2.1.0 proto 2 power-cap 0 dBm air-cap 11000 ms budget 300000 ms per 600 s softdevice ok fwupdate 1`; the ESP32 checks `proto` (2) at start and sends nothing to other versions; `fwupdate 1` = the update commands below |
| `fw info` / `begin` / `data` / `end` / `install` / `abort` | firmware update over this line, see [Update over the UART](#update-over-the-uart) |

Example answer:
```
ok sent seq 7A group 2 code 14 id 2EA5 b12 F8  A 16 rounds 96 frames 142 ms  B 69 rounds 414 frames 600 ms  round 8701 us
  6 freqs 3 bands  timing us min/avg/max:  A ramp 40/40/41 frame 1431/1431/1432 slot 1436/1450/1460  B ...
```
(one line; the numbers here are only an illustration, real ones come from the board).
`ramp` = TXEN → READY, `frame` = TXEN → DISABLED, `slot` = start of one frame → start of the next.

Received frames (with `rx on`; in practice none arrive, see above): `rx id 2EA5 seq 79 group 2 code 05 b10 05 b12 F8 rssi -61 k 56 mhz 2404`, one line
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

`python3 tools/check_frame.py` (from the repository root) builds `src/lumaro_frame.cpp`,
`src/txplan.cpp`, `src/txlimit.cpp` and `src/fwupdate.cpp` for the PC, and `src/main.cpp` with
the stand-ins in `test/stub/` (Arduino, radio, board, a simulated flash):

- 144 frames (3 remotes × 6 cases × K 56/7C/9A/00/FF, preamble 1/8/16/24) compared with the
  independent Python version `tools/lumaro_frame.py`;
- receive self test on 2000 random frames (all bands): the sync must not occur before its real
  position, frames with up to 3 wrong chips per symbol must decode (and give back their K), a frame
  with a corrupted byte must fail the CRC;
- the captured frame (remote 1, seq 60, C1 01) must give byte 11 = 51 / 77 / 95 on the three bands;
- frequency list, K mapping, subset and survey-list parsing (`txplan`);
- the captured remote frames in `tools/testdata/captured_frames.json` (see `tools/capture_frames.py`);
- `txlimit`: strict numbers, checksum, power cap;
- `test/cmd_test.cpp`, the commands as the ESP32 sends them: power cap, air-time cap, the budget
  (`err busy`, retry time, nothing sent when refused), overlong and merged lines, the
  `send/hold … SEQ*XX` form, strict numbers, `rxcfg` limits, `ver`, SoftDevice refusal, radio
  timeout, a USB port that is open but not read.
- the firmware update (`test/fwupdate_test.cpp`): CRCs, the whole `fw` sequence, repeated, skipped
  and corrupt chunks, every check of `fw end` / `fw install`, the timeout, and the copy with a power cut
  after each of its ~2300 flash operations (the result must be the old firmware, no application, or
  the complete new one).
