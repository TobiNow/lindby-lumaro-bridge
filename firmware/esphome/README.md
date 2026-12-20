# ESPHome: ESP32-S3 Wi-Fi side

```
                                  ┌──UART──> nRF52840 (../nrf52840-transmitter) ))) lamp
Home Assistant <──Wi-Fi──> ESP32-S3 (this)
                                  └──SPI───< nRF24L01+ <))) original remotes
```

- **Sending:** the ESP32-S3 sends one line per press to the nRF52840, with the counter and a
  checksum (`send 14 2 2EA5 F8 7B*XX`, `hold 18 2 2000 2EA5 F8 7C*XX`), and reads its answers.
  All transmit radio work happens in the nRF52840. See [Sending](#sending).
- **Receiving:** the nRF24L01+ is wired directly to the ESP32-S3 and hears the lamps' own remotes
  (`nrf24_esp.h`: SPI driver and receive task; `lumaro_rx.h`: decoding, presses, learning).
  The nRF52840 cannot receive the remote (see [docs/research-log.md](../../docs/research-log.md)).

The YAML is generated: edit [gen_yaml.py](gen_yaml.py) and run `python3 gen_yaml.py` here; don't
edit `lumaro-bridge.yaml` by hand.

## Lamps and remotes

The box has **4 lamp slots**. A slot is one lamp (or one group of lamps) and stores the remote it is
paired with: the remote's ID (bytes 5–6), byte 12, and the group. The box sends **as that remote**,
so the lamp needs no new pairing: it keeps its own remote, and the box learns that remote by
listening. All slots start unlearned (`default_remote_id: "0x0000"`); with e.g.
`default_remote_id: "0x2EA5"` slot 1 starts with that remote (plus `default_remote_b12`,
`default_group`).
Learned slots are saved in flash and survive restarts.

### Teaching the box a remote

1. Choose a free slot: the diagnostic text **Lamp N remote** shows "not learned".
2. Press **Lamp N learn remote**. The text sensor **Learn status** says what to do.
3. On the remote that is paired with this lamp, tap the lamp's **group ON button** (e.g. **G2 ON**)
   about once a second. Keep tapping the **same** button: Learn status goes through steps
   1/3 (remote ID), 2/3 (group and button) and 3/3 (byte 12, checked with the frame's CRC).
4. Stop when it says `Lamp N learned: remote XXXX, byte 12 YY, group G`. The group comes from
   the button you tapped (G2 ON → group 2).
5. Switch Lamp N on and off once. If the slider and the lamp disagree, press **Lamp N resync**
   (after learning the box assumes 100 %, warmest).

**Stop learning** cancels. After 60 s without success learning stops by itself and changes
nothing. **Lamp N forget remote** clears a slot; learning into a used slot replaces it. Learning
only listens: nothing is sent or paired. Two lamps on the same remote work if they are in
different groups (learn each with its own group ON button).

## Entities in Home Assistant

| Entity | What it does |
|---|---|
| **Lamp 1–4** (lights) | on/off, **brightness** and **colour temperature** sliders per lamp slot |
| **Target lamp** (select) | the lamp the buttons below act on |
| ON, OFF, Brightness 10/20/50/75 %, Brightness +/−, **Brightness ± (hold 2 s)**, Warmer, Colder, Warm white, Cool white, Daylight, Cold daylight, Night light, Memory on/off, Timer 10/20/30/60 min (buttons) | the remote's other buttons, sent as the target lamp's remote and group. "Easy dim" exists but is hidden by default. Lock is left out on purpose (it locks the remote) |
| **Last remote press** (text) | what an original remote last sent, e.g. `brightness -, group 0 (remote 2EA5, lamp 1)` or `brightness + held 2.1 s, …` |
| **Learn status** (text) | instructions and result while learning |
| Lamp N learn remote, Lamp N forget remote, Stop learning (configuration) | learning, see above |
| Lamp N resync, Lamp N state (no radio) (configuration) | correcting the state, see below |
| Lamp N remote (diagnostic) | the learned remote of slot N (`2EA5 / F8, group 2`) or "not learned" |
| Receiver connected, Receiver packets, Transmitter connected (diagnostic) | nRF24 set up and answering; packets received; nRF52840 answers (status every 30 s) |
| Transmitter firmware (diagnostic) | the nRF52840's firmware and UART protocol, e.g. `2.1.0 (protocol 2)`, or why nothing is sent (`too old …`) |
| Transmitter update, Transmitter update progress (diagnostic) | the update of the nRF52840 from the firmware built into the ESP32: `… up to date`, `updating …`, `transmitter updated to …`, `… failed: …`; progress in % |
| Allow transmitter update, Install built-in transmitter firmware (configuration) | manual reinstall or downgrade of the transmitter, see [Transmitter firmware update](#transmitter-firmware-update) |
| Simulate transmitter, Simulated line (configuration) | **only with the substitution `debug: "true"`** (otherwise internal, the switch always off): test without the nRF52840; the ESP32 answers its own commands, and a typed `rx id 2EA5 seq 79 group 2 code 05` line acts like a remote press |

## How the sliders work

The lamp has no "set brightness to x" command, only buttons: presets (10/20/50/75 %, warmest WW,
coldest CDL, and CW / DL in between) and single steps (+/−, warmer/colder). So the ESP32 keeps an
**estimate** of every lamp (on/off, brightness step 0–15, colour step 0–20; `lumaro.h`) and, when
a slider moves, presses the fewest buttons to get there, one tap at a time:

- brightness 60 %: "50 %" preset, then "+" (or just "+" from where the lamp is, if that's shorter)
- colour: warmer/colder steps from the estimate, or WW / CDL as a jump point first if that's
  shorter (WW and CDL are exact, so they also correct a drifted estimate)
- order: on/off first, then brightness, then colour

PC simulation over all 580,000 start/target combinations: always reaches the target, on average
3.7 taps, at most 17. One tap takes ~0.9 s (like the original remote).

## Sending

Every press goes through **one transmit queue** (buttons, actions and the planner alike), one at
a time: the next line goes to the nRF52840 only after the answer to the previous one (`ok sent`,
`ok held`, `err …`) or after its timeout (tap 4 s, hold its time + 4 s), and not earlier than
0.9 s (tap) or the hold time + 0.9 s after it was sent, as before. So a hold and several buttons
pressed at once are sent one after the other; nothing is lost or merged.

- **`err busy … retry N ms`** (the nRF52840's air-time budget is used up, see its README): the
  press stays at the head of the queue and is sent again after N ms (0.5–60 s).
- **Other errors and timeouts:** the press is given up and logged (it is not repeated, so a
  "+" is never sent twice); a planner step then shows the lamp's estimate again.
- **Rate limit:** presses from buttons and actions first pass an air-time token bucket (30 s,
  refilled with 24 s per minute; a tap costs 0.75 s, a hold its time + 0.6 s). Normal use, even a
  button every 2 s without end, never reaches it; an automation stuck in a loop gets at most
  ~40 % air time, and the rest is logged as "rate limit … not sent". The queue holds 16 presses.
  The planner is not rate-limited: it stops by itself when the lamps match.
- **Version check:** at start (and whenever the nRF52840 restarts) the ESP32 asks `ver`. If the
  nRF52840 runs firmware with another UART protocol than 2, nothing is sent, the log says why and
  the diagnostic **Transmitter firmware** shows it.
- `log_level` (substitution, default `INFO`): `DEBUG` also logs every planner step and nRF52840
  line.

The lamp model (substitutions at the top of `gen_yaml.py`, set by name):

| Substitution | Default | Meaning |
|---|---|---|
| `bri_steps` | 15 | brightness taps from the highest to the lowest level |
| `bri_min_pct` | 1 | how the lowest level is shown in Home Assistant (it is one tap below the 10 % preset) |
| `bri_p20`, `bri_p50`, `bri_p75` | 3, 7, 11 | positions of the 20 / 50 / 75 % presets above the lowest level (10 % = 1); assumed evenly spaced, not counted yet |
| `ct_steps` | 20 | colour taps from warmest to coldest |
| `ct_cw`, `ct_dl` | 5, 14 | positions of the CW / DL presets (estimates) |
| `bri_full_ms`, `ct_full_ms` | 5000, 5500 | holding +/− or warmer/colder fades through the whole range in this time |
| `warm_kelvin`, `cold_kelvin` | 2700, 6500 | colour range shown in Home Assistant (the lamp's real values are unknown) |

Home Assistant shows the presets with exactly their own value (the 50 % button gives 50 %), the
steps in between are interpolated. The box checks the model at boot and uses the defaults if the
values don't fit together.

## Keeping the state right

- **Automatic:** the estimate follows every confirmed transmission of the box (`ok sent …`,
  `ok held …`) and every press of a learned remote that the nRF24 hears: group ON/OFF, ON/OFF,
  presets, steps. **Holds** count by their duration: the receiver follows a press across its
  hold stages, and at the release the box adds `time × steps / full range` (the slider moves
  after the release). A press with **group 0** (no group selected on the remote yet) acts on
  all groups, so it updates every slot learned from that remote. Our own frames are recognised
  as echo and not counted twice. The estimate is saved in flash and survives restarts.
- **Correcting by hand:**
  - **Lamp N resync** (button, configuration section): sends absolute jump points again: the
    group's ON/OFF, the brightness preset nearest the slider, WW or CDL, then the steps. Use it
    when the lamp doesn't match the sliders.
  - **Lamp N state (no radio)** (configuration section): sets on/off in Home Assistant
    **without sending**, e.g. after a power cut (the lamp then comes on at 100 %, warmest, so
    resync afterwards).

### Actions

Home Assistant names them `esphome.lumaro_bridge_<action>`; `lamp` is the slot 1–4.

| Action | Parameters | Effect |
|---|---|---|
| `lumaro_send_code` | `lamp`, `code` | one tap of any button; `code` decimal, e.g. 20 = 0x14 = G2 OFF |
| `lumaro_hold` | `lamp`, `code`, `ms` | hold a button for 100–10000 ms (e.g. 24 = 0x18 = brightness −) |
| `lumaro_set_state` | `lamp`, `state` | as "Lamp N state (no radio)" |
| `lumaro_resync` | `lamp` | as "Lamp N resync" |
| `lumaro_learn` | `lamp` | as "Lamp N learn remote" |

### Counter

Byte 7 is a counter. The box keeps one per remote: each command uses one above the highest value
sent or heard from that remote, and the slots are saved in flash. After a reboot it continues at
the saved value plus `seq_boot_offset` (default 32). The counters are saved at most every 10 s,
and synced to flash after every burst of sends (at most every 5 s), so a power cut loses at most
a few; 32 covers more than one longest planner run (17 taps) and stays well inside the window of
128 that counts as "newer".

It is **not known** whether the lamp checks the counter. The tests so far point to no: the lamp
reacted to the box after the real remote had been used many times in between (see the research
log). Whether the real remote still works right after the box has sent higher counters is not yet
confirmed. If the lamp does check counters, the original remote may be ignored for up to 32
presses after a reboot of the box, until its own counter catches up. This will be verified in the
lamp test.

## Transmitter firmware update

The nRF52840 transmitter firmware is **built into the ESP32 firmware**: `gen_yaml.py` turns
`tools/setup-gui/assets/transmitter.uf2` into `nrf_image.h` (version, size, CRC-32 and the image),
and `tx_update.h` installs it over the UART with the transmitter's `fw` commands
([its README](../nrf52840-transmitter/README.md#update-over-the-uart)). So a new transmitter version
reaches the box together with an ESP32 update, over USB or the encrypted, key-protected ESPHome
OTA; nothing new can reach the transmitter without that key.

- **Automatic:** whenever the transmitter reports its version (at the ESP32's start and after every
  restart of the transmitter), the ESP32 compares it with the built-in one:
  - same version: nothing happens;
  - built-in newer: the ESP32 installs it, after checking that the transmitter can be updated over
    the UART (`fwupdate 1` in `ver`, firmware 2.1.0 or later), that `fw info` says `ok`, the board,
    that the image fits, and that its TX power cap is not higher than the running one's;
  - transmitter newer: kept (no automatic downgrade); only its UART protocol is checked;
  - transmitter older than 2.1.0: **Transmitter update** says to install the built-in version once
    over USB (the UF2 drive).

  At most 3 automatic attempts per start of the ESP32, 30 s apart.
- **Manual:** turn on **Allow transmitter update** (configuration), then press **Install built-in
  transmitter firmware** within 2 minutes. This installs the built-in version whatever the
  transmitter runs (reinstall, downgrade, tests). The switch turns itself off after the press, and
  after 2 minutes without one, so an automation or a stray click alone does nothing. All other
  checks still apply.
- **During the update** (about 30 s for the 87 KB image at 115 200 baud): the transmit queue first
  sends what it holds, then lamp commands are paused. Buttons and actions are refused with
  "transmitter update running" in the log; slider changes wait and are carried out afterwards.
  **Transmitter update** shows the steps, **Transmitter update progress** the percentage, and the
  log has every attempt and every repeated chunk. Each 64-byte chunk is answered before the next is
  sent; a damaged or lost one is sent again (up to 5 times).
- **Afterwards:** the transmitter restarts and the ESP32 asks `ver` until it reports the new
  version (up to 30 s after the copy).
- **If something fails:** before `fw install` the transmitter keeps running its old firmware
  unchanged. If it doesn't answer after the install (e.g. a power cut during the copy, which takes a few seconds), it is
  in its UF2 bootloader: unplug the RAW wire, connect USB, double-tap reset and copy
  `transmitter.uf2` to the NICENANO drive.

A new transmitter version is brought in by replacing `tools/setup-gui/assets/transmitter.uf2` and
running `python3 gen_yaml.py`. `nrf_image.h` refuses to compile with an image that speaks another
UART protocol than this ESP32 firmware.

## Setup

1. `cp secrets.example.yaml secrets.yaml` and fill in Wi-Fi and keys (git ignores `secrets.yaml`).
2. Check the substitutions at the top of `gen_yaml.py` (default remote, pins, lamp model) and run
   `python3 gen_yaml.py`.
3. Build: `esphome compile lumaro-bridge.yaml`
4. First flash over USB (the board's COM port):
   `esphome run lumaro-bridge.yaml --device /dev/serial/by-id/usb-1a86_USB_Single_Serial_…`.
   Later updates can go over Wi-Fi: `esphome run lumaro-bridge.yaml --device lumaro-bridge.local`.
   They are **encrypted and require the API key** (`ota: encryption: {}` takes the key of `api:`);
   the box refuses uploads without it. There is no fallback hotspot, captive portal or web
   upload. To change the Wi-Fi, edit `secrets.yaml` and flash over USB.
5. In Home Assistant: Settings → Devices → ESPHome → add `lumaro-bridge`, with the API key from
   `secrets.yaml`.

## Wiring

nRF52840 (transmitter), UART:

| ESP32-S3 | | Pro Micro nRF52840 |
|---|---|---|
| GPIO 17 (TX) | → | 008 (P0.08, RX) |
| GPIO 18 (RX) | ← | 006 (P0.06, TX) |
| GND | — | GND |
| 3V3 | → | RAW |

RAW is the Pro Micro's battery input, so the ESP32's 3V3 can feed it.

> [!CAUTION]
> **Never plug a USB cable into the Pro Micro nRF52840 while its RAW pin is wired to the ESP32.**
> Its charging circuit would push up to ~4.2 V into the ESP32's 3.3 V rail. To flash or test the
> Pro Micro over USB, disconnect the RAW wire first (GND and the data wires can stay).
> Details and alternatives: [README.md](../../README.md#hardware-and-wiring).

nRF24L01+ (receiver), SPI:

| nRF24 | ESP32-S3 |
|---|---|
| VCC | 3V3 (directly, no adapter; a 10–100 µF capacitor across VCC/GND helps) |
| GND | GND |
| CE | GPIO 9 |
| CSN | GPIO 10 |
| SCK | GPIO 12 |
| MOSI | GPIO 11 |
| MISO | GPIO 13 |
| IRQ | GPIO 14 (connected, not used yet) |

The receiver listens on 2475 MHz (`nrf24_mhz`), 1 Mbit/s, CRC off. Its pipe addresses are
40 chips of the remote's own frame (the learned remote ID), so it only hears the learned remotes;
with more than 2 remotes learned it switches between them every 250 ms.

## Test

`python3 tools/check_frame.py` (from the repository root) tests on the PC:

- `lumaro.h`: the line parser with lines in exactly the format the nRF52840 firmware prints, the
  lamp model and brightness scale (every step must come back unchanged from the light entity),
  group 0, timed holds, the slots, and the planner over every start/target combination;
- `tx_update.h`: the transmitter update against the transmitter's own update code
  (`fwupdate.cpp` on a simulated flash) over a simulated 115 200 baud line: automatic decisions
  (newer, equal, older, 2.0.0, unreadable version), the manual reinstall of the real built-in
  image, damaged, lost and late lines, a blocked bootloader (3 attempts, then none), a higher power
  cap, a reset during the transfer, a transmitter that dies or reports another version after the
  install, a busy queue; and that `nrf_image.h` matches the UF2;
- `lumaro_rx.h`: the decoder against the Python decoder on 4000 recorded nRF24 packets
  (`test/rx_vectors.txt`), and an emulated nRF24 receiving frames built by the transmitter code:
  presses, echo, unknown remotes, holds (also with a lagging main-loop clock and a misread frame),
  bit errors, 4 remotes, learning and its timeout.
