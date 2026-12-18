# ESPHome: ESP32-S3 Wi-Fi side

```
Home Assistant --Wi-Fi--> ESP32-S3 (this) --UART--> nRF52840 (../nrf52840-transmitter) ))) lamp
```

The ESP32-S3 only talks text to the nRF52840 (`seq 7B`, `send 14 2`) and reads its answers.
Everything radio-related stays in the nRF52840 firmware.

## Entities in Home Assistant

| Entity | What it does |
|---|---|
| **Group 1–4** (lights) | on/off, **brightness** and **colour temperature** sliders per lamp group |
| **Target group** (select) | group the buttons below act on (No group, Group 1–4), default Group 2 |
| ON, OFF, Brightness 10/20/50/75 %, Brightness +/−, Warmer, Colder, Warm white, Cool white, Daylight, Cold daylight, Night light, Memory on/off, Timer 10/20/30/60 min (buttons) | the remote's other buttons, sent for the target group. "Easy dim" exists but is hidden by default. Lock is left out on purpose (it locks the remote) |
| **Last remote press** (text) | what the original remote last sent, e.g. `G2 ON, group 2` |
| Group N resync, Group N state (no radio) (configuration) | correcting the state, see below |
| Remote signal, Remote counter, Transmitter connected (diagnostic) | signal of the last press heard, current counter, whether the nRF52840 answers (status every 30 s) |

## How the sliders work

The lamp has no "set brightness to x" command, only buttons: presets (10/20/50/75 %, warmest
WW, coldest CDL, and CW / DL in between) and single steps (+/−, warmer/colder). So the ESP32 keeps
an **estimate** of every group (on/off, brightness step 0–15, colour step 0–20; `lumaro.h`) and,
when a slider moves, presses the fewest buttons to get there, one tap at a time:

- brightness 60 %: "50 %" preset, then "+" (or just "+" from where the lamp is, if that's shorter)
- colour: warmer/colder steps from the estimate, or WW / CDL as a jump point first if that's
  shorter (WW and CDL are exact, so they also correct a drifted estimate)
- order: on/off first, then brightness, then colour

PC simulation over all 580,000 start/target combinations: always reaches the target, on average
3.7 taps, at most 17. One tap takes ~0.9 s for now (like the original remote), so a big
colour change takes a few seconds.

Assumptions you can change in the substitutions (`lamp_params`, `warm_kelvin`, `cold_kelvin`):
steps are evenly spaced from 10 % to 100 %; CW sits at colour step 5 and DL at 14; one hold stage
of the original remote fades about 3 steps; the colour range is shown as 2700–6500 K.

## Keeping the state right

- **Automatic:** the estimate follows every confirmed transmission (`ok sent …`) and every press
  of the **original remote** (same remote ID): group ON/OFF, ON/OFF with the selected group,
  presets, steps, holds (estimated). The sliders move with it. Presses of other remotes are shown
  but don't change anything. The estimate is saved in flash and survives restarts.
- **Correcting by hand:**
  - **Group N resync** (button, configuration section): sends absolute jump points again: the
    group's ON/OFF, the brightness preset nearest the slider, WW or CDL, then the steps. Use it
    when the lamp doesn't match the sliders. Also as the action `lumaro_resync` (`group`).
  - **Group N state (no radio)** (configuration section): sets on/off in Home Assistant
    **without sending**, e.g. after a power cut (the lamp then comes on at 100 %, warmest, so
    resync afterwards). Also as the action `lumaro_set_group_state` (`group`, `state`).
- Other action: `lumaro_send_code` with `code` (decimal, e.g. 20 = 0x14 = G2 OFF) and `group`.

Home Assistant names the actions `esphome.lumaro_bridge_<action>`.

The counter (byte 7) is kept on the ESP32: each command uses one above the highest value sent or
heard from the original remote. It has its own flash slot and is written to flash right after it
is chosen, before the frame goes out, so a reboot never reuses a counter. Counters heard from the
remote are saved with the next flash batch. After a reboot the counter starts at the saved value
plus `seq_boot_offset` (substitution, default 2). The final offset is decided after the lamp tests
show whether the lamp rejects old or repeated counters (see docs/research-log.md).

## Setup

1. `cp secrets.example.yaml secrets.yaml` and fill in Wi-Fi and keys (git ignores `secrets.yaml`).
2. Check the substitutions at the top of `lumaro-bridge.yaml` (remote ID, UART pins).
3. Build: `esphome compile lumaro-bridge.yaml`
4. First flash over USB (the board's COM port): `esphome run lumaro-bridge.yaml --device /dev/ttyACM0`.
   Later updates go over Wi-Fi.
5. In Home Assistant: Settings → Devices → ESPHome → add `lumaro-bridge`, with the API key from
   `secrets.yaml`.

**Flashing this replaces the nRF24 scanner firmware on the ESP32-S3.** Keep the scanner until the
lamp reacts to the nRF52840. To go back: `pio run -e esp32s3 -t upload` in `tools/nrf24-scanner`.

## Wiring

| ESP32-S3 | nRF52840 (Pro Micro) |
|---|---|
| GPIO 17 (TX) | 008 (P0.08, RX) |
| GPIO 18 (RX) | 006 (P0.06, TX) |
| GND | GND |
| 5V | RAW |

Power: RAW is the Pro Micro's battery input, so the ESP32's 3V3 can feed it. **Never plug USB
into the Pro Micro while RAW is wired to the ESP32** (its charger would push ~4.2 V into the
ESP32's 3.3 V rail). Details and alternatives: [README.md](../../README.md#hardware-and-wiring).

## Test

`python3 tools/check_frame.py` (from the repository root) tests `lumaro.h` on the PC: the line
parser with lines in exactly the format the nRF52840 firmware prints, the lamp model, and the
planner over every start/target combination.
