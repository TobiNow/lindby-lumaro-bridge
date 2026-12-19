# ESPHome: ESP32-S3 Wi-Fi side

```
                                  ┌──UART──> nRF52840 (../nrf52840-transmitter) ))) lamp
Home Assistant <──Wi-Fi──> ESP32-S3 (this)
                                  └──SPI───< nRF24L01+ <))) original remotes
```

- **Sending:** the ESP32-S3 sends text commands to the nRF52840 (`seq 7B`, `send 14 2 2EA5 F8`,
  `hold 18 2 2000 2EA5 F8`) and reads its answers. All transmit radio work happens in the nRF52840.
- **Receiving:** the nRF24L01+ is wired directly to the ESP32-S3 and hears the lamps' own remotes
  (`nrf24_esp.h`: SPI driver and receive task; `lumaro_rx.h`: decoding, presses, learning).
  The nRF52840 cannot receive the remote (see [docs/research-log.md](../../docs/research-log.md)).

The YAML is generated: edit [gen_yaml.py](gen_yaml.py) and run `python3 gen_yaml.py` here; don't
edit `lumaro-bridge.yaml` by hand.

## Lamps and remotes

The box has **4 lamp slots**. A slot is one lamp (or one group of lamps) and stores the remote it is
paired with: the remote's ID (bytes 5–6), byte 12, and the group. The box sends **as that remote**,
so the lamp needs no new pairing: it keeps its own remote, and the box learns that remote by
listening. Slot 1 starts with remote 1 (ID 2EA5, byte 12 F8, group 2), see the substitutions;
with `default_remote_id: "0x0000"` all slots start unlearned (the setup wizard builds that way).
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
| Simulate transmitter, Simulated line (configuration) | test without the nRF52840: the ESP32 answers its own commands, and a typed `rx id 2EA5 seq 79 group 2 code 05` line acts like a remote press |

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
the saved value plus `seq_boot_offset` (default 2). The lamp does not seem to check the counter:
it reacted to the box after the real remote had been used many times in between, and the real
remote kept working after the box had sent higher counters (see the research log).

## Setup

1. `cp secrets.example.yaml secrets.yaml` and fill in Wi-Fi and keys (git ignores `secrets.yaml`).
2. Check the substitutions at the top of `gen_yaml.py` (default remote, pins, lamp model) and run
   `python3 gen_yaml.py`.
3. Build: `esphome compile lumaro-bridge.yaml`
4. First flash over USB (the board's COM port):
   `esphome run lumaro-bridge.yaml --device /dev/serial/by-id/usb-1a86_USB_Single_Serial_…`.
   Later updates can go over Wi-Fi.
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
- `lumaro_rx.h`: the decoder against the Python decoder on 4000 recorded nRF24 packets
  (`test/rx_vectors.txt`), and an emulated nRF24 receiving frames built by the transmitter code:
  presses, echo, unknown remotes, holds (also with a lagging main-loop clock and a misread frame),
  bit errors, 4 remotes, learning and its timeout.
