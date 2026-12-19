# Lindby Lumaro remote bridge

## What this project does

A **bridge between the Lindby Lumaro track-light system and ESPHome, and through it Home
Assistant**. A small box (ESP32-S3 running ESPHome, plus two cheap 2.4 GHz radio boards) sends the
same 2.4 GHz frames as the lamp's original 31-button remote (Art.-No. 10027013, PCB "LAMDEN
Lighting CCT+RGB-31Key"). The lamps then show up in Home Assistant as normal lights with on/off,
brightness and colour temperature.

```
                                     ┌──UART──> nRF52840  ))) 2.4 GHz ))) lamp
Home Assistant <──Wi-Fi──> ESP32-S3 (ESPHome)
                                     └──SPI───< nRF24L01+ <))) original remote
```

- The **nRF52840** sends as the lamp's own remote, so the lamp needs no new pairing.
- The **nRF24L01+** hears the original remotes: Home Assistant follows presses on the remote, and
  the box learns a lamp's remote just by listening.
- Up to 4 lamps (one per remote group or remote); the original remotes keep working.

## Get started quickly

### Hardware you need

| Part | Notes |
|---|---|
| ESP32-S3 board | Wi-Fi + ESPHome. Used here: diymore ESP32-S3 N16R8; any ESP32 with Wi-Fi and a free UART works (adjust the pins) |
| Pro Micro nRF52840 | the transmitter. nice!nano clone, also sold as "SuperMini nRF52840", with UF2 bootloader |
| nRF24L01+ module | the receiver. Used here: nRF24L01+PA+LNA with external antenna, powered directly from 3V3 (no adapter board) |
| 10–100 µF capacitor | optional, across the nRF24's VCC/GND |
| 12 jumper wires | female–female (Dupont): 4 for the nRF52840, 8 for the nRF24 |
| USB-C power supply + cable | 5 V, 1 A is plenty; the cable must carry data for flashing |
| Tweezers or a short wire | to tap the Pro Micro's RST to GND (bootloader) |
| Box | optional |

### Setup wizard (experimental)

The setup wizard [tools/setup-gui](tools/setup-gui) walks you through everything:

1. checking that you have every part;
2. checking your computer and installing ESPHome into its own folder;
3. entering your Wi-Fi details;
4. flashing the nRF52840, then the ESP32, one at a time over USB before anything is wired;
5. the wiring;
6. adding the box to Home Assistant and teaching it your remote.

> [!WARNING]
> **Experimental:** the wizard has not been fully tested yet. It is meant for **Linux only** and has
> only been tried on Linux so far. If a step fails, the manual way is described in
> [firmware/esphome](firmware/esphome) and [firmware/nrf52840-transmitter](firmware/nrf52840-transmitter).

> [!CAUTION]
> **Never plug a USB cable into the Pro Micro nRF52840 while its RAW pin is wired to the ESP32.**
> Its charging circuit would push up to ~4.2 V into the ESP32's 3.3 V rail. To flash or test the
> Pro Micro over USB, disconnect the RAW wire first (GND and the data wires can stay).

You need `git` and a Rust toolchain ([rustup.rs](https://rustup.rs)). Everything else (Python
check, ESPHome, compiler) is handled by the wizard.

```
git clone https://github.com/TobiNow/lindby-lumaro-bridge.git
cd lindby-lumaro-bridge/tools/setup-gui
cargo run --release
```

The first `cargo run` compiles the wizard (a few minutes); later starts are instant. You can
also start the built program directly: `tools/setup-gui/target/release/lumaro-setup`.

## Status

| Part | State |
|---|---|
| Protocol | fully decoded: 802.15.4-style DSSS at 1 Mchip/s, 6 frequencies, frame layout, checksum (band-dependent), CRC, all 31 button codes, transmit timing, hold stages ([docs/protocol.md](docs/protocol.md)) |
| Lamp reacts | **yes** (2026-12-19): on/off, groups, brightness and colour presets, steps and holds sent by the nRF52840 ([firmware/nrf52840-transmitter](firmware/nrf52840-transmitter)) |
| Receiving the remote | nRF24L01+ on the ESP32-S3: every press of a learned remote, holds with their duration, our own frames as echo. The nRF52840 cannot receive the remote (tested in detail, see the research log) |
| ESPHome / Home Assistant | working: 4 lamp slots with on/off, brightness and colour-temperature sliders, the remote's other buttons, state that follows the original remote, learning a remote by listening, manual correction ([firmware/esphome](firmware/esphome)) |
| Pairing a new remote ID | not needed: the box learns the lamp's own remote by listening and sends as that remote |
| Open | positions of the 20/50/75 % presets and of CW/DL on the step scales (estimated); which of the 6 frequencies the lamp really needs; the counter check of the lamp (it seems to accept any counter) |

## Hardware and wiring

Parts: see [Hardware you need](#hardware-you-need).

### Connections

ESP32-S3 in the middle (only the pins used are drawn, not their positions on the board),
nRF24L01+ on the left (pin names, not the module's pin order: go by the labels on your module),
Pro Micro nRF52840 on the right as seen from the component side with USB at the top (real pin
order). Arrows show the direction; only the four marked pins (●) on the Pro Micro need header
pins. 3V3 and GND are drawn on both sides of the ESP32: the nRF24 and the Pro Micro can share the
same 3V3 pin, and any GND pin works.

```
                                Home Assistant
                                      ▲
                                      ┊ Wi-Fi
                                      ▼
  ┌────────────┐        ┌────────────────────────────┐            ┌───[ USB-C ]───┐
  │ nRF24L01+  │        │     ESP32-S3 (ESPHome)     │       B-   │ o           o │  B+
  │         CE ●◄───────● GPIO 9             GPIO 18 ●◄───────────│ ●  006  RAW ● │◄───┐  3V3 → RAW
  │        CSN ●◄───────● GPIO 10            GPIO 17 ●───────────►│ ●  008  GND o │    │
  │        SCK ●◄───────● GPIO 12                GND ●────────────│ ●  GND  RST o │    │
  │       MOSI ●◄───────● GPIO 11                3V3 ●──┐         │ o  GND  VCC o │    │
  │       MISO ●───────►● GPIO 13                    │  │         │ o  017  031 o │    │
  │        IRQ ●───────►● GPIO 14                    │  │         │ o  020  029 o │    │
  │        VCC ●◄───────● 3V3                        │  │         │ o  022  002 o │    │
  │        GND ●────────● GND                        │  │         │ o  024  115 o │    │
  └────────────┘        └─────────────┬──────────────┘  │         │ o  100  113 o │    │
       (((                            │ USB-C           │         │ o  011  111 o │    │
  2.4 GHz from the                    │                 │         │ o  104  010 o │    │
  original remotes             USB power supply         │         │ o  106  009 o │    │
                                                        │         └──[ antenna ]──┘    │
                                                        └──────────────────────────────┘
                                                                         )))
                                                                  2.4 GHz to the lamp
```

| ESP32-S3 | Wire | Pro Micro nRF52840 | Signal |
|---|---|---|---|
| GPIO 17 | → | **008** (P0.08) | commands, ESP32 TX → nRF RX |
| GPIO 18 | ← | **006** (P0.06) | answers, nRF TX → ESP32 RX |
| GND | — | **GND** | common ground |
| 3V3 | → | **RAW** | power for the nRF52840 (RAW = battery input, 3.3 V counts as a nearly empty cell) |

UART: 115200 baud, 3.3 V logic on both sides (no level shifter needed).

**Power:** RAW is the Pro Micro's battery input (labelled "BATTERY+", same as B+, made for one
Li-ion cell, ~3.0–4.2 V), so the ESP32-S3's 3V3 pin can feed it directly. No solder jumper needed.

> [!CAUTION]
> **Never plug a USB cable into the Pro Micro nRF52840 while its RAW pin is wired to the ESP32.**
> Its charging circuit would push up to ~4.2 V into the ESP32's 3.3 V rail. To flash or test the
> Pro Micro over USB, disconnect the RAW wire first (GND and the data wires can stay).

- Don't feed power into the Pro Micro's **VCC** pin: it's a 3.3 V **output** of its regulator,
  switched off when P0.13 is low.
- Alternative: give the Pro Micro its own USB cable from the same power supply and leave the RAW
  wire out (GND stays connected).

### nRF24L01+ (receiver)

| nRF24 | ESP32-S3 | |
|---|---|---|
| VCC | 3V3 | directly, no adapter; shares the 3V3 pin with the Pro Micro's RAW |
| GND | GND | |
| CE | GPIO 9 | |
| CSN | GPIO 10 | |
| SCK | GPIO 12 | |
| MOSI | GPIO 11 | |
| MISO | GPIO 13 | |
| IRQ | GPIO 14 | connected, not used yet |

On the diymore board the 5 V pin is dead on USB power unless its IN-OUT jumper is closed; leave
it open and use 3V3.

## Layout

| Path | Content |
|---|---|
| [docs/protocol.md](docs/protocol.md) | the protocol, short and clean |
| [docs/hardware.md](docs/hardware.md) | boards, wiring, what was ruled out and why |
| [docs/research-log.md](docs/research-log.md) | the full reverse-engineering log with evidence |
| [firmware/nrf52840-transmitter](firmware/nrf52840-transmitter) | PlatformIO firmware, serial console (USB and UART) |
| [firmware/nrf52840-selftest](firmware/nrf52840-selftest) | first flash on a new board: LED, USB/UART echo, SoftDevice and interrupt check (no radio) |
| [firmware/esphome](firmware/esphome) | ESPHome configuration for the ESP32-S3 (Wi-Fi, Home Assistant, nRF24 receiver, lamp slots and learning) |
| [tools/setup-gui](tools/setup-gui) | setup wizard (Rust, egui): parts, flashing both boards, Wi-Fi, wiring, Home Assistant |
| [tools/lumaro_frame.py](tools/lumaro_frame.py) | Python reference of the frame encoding |
| [tools/check_frame.py](tools/check_frame.py) | all PC tests: firmware frame code vs. the Python reference, receive self test, captured frames |
| [tools/capture_frames.py](tools/capture_frames.py), [tools/testdata](tools/testdata) | captured remote frames (from the nRF24 logs) as test data |
| [tools/bridge_console.py](tools/bridge_console.py) | test console: drives the nRF52840 while the nRF24 listens |
| [tools/send_test.py](tools/send_test.py) | send test: `on` / `off` (G2 ON / OFF) etc. from the command line via the nRF52840 |
| [tools/rx_diag.py](tools/rx_diag.py) | receive diagnostics for the nRF52840 (bursts, scan, chips, bletest); result: the nRF52840 cannot receive the remote, the nRF24 does that |
| [tools/nrf24-scanner](tools/nrf24-scanner) | ESP32-S3 + nRF24 research receiver firmware and the decoding scripts (the box itself runs ESPHome) |

## Credits

- Inspired by [lindby-velua-rf-bridge](https://github.com/HenrikBiscuit/lindby-velua-rf-bridge)
  by HenrikBiscuit (MIT), which does the same for the Lindby Velua lamp with an ESP32 and a
  CC2500. The Lumaro remote uses a completely different protocol, so **no code from that project
  is in the transmitter**. The nRF24 scanner in [tools/nrf24-scanner](tools/nrf24-scanner)
  started from that project's nRF24 tools (same wiring and register helpers); its license notice
  is kept there.
- The idea of sending 802.15.4 chips as plain 1 Mbit GFSK comes from the published WazaBee
  research (pivoting between BLE and 802.15.4 radios).

## AI Disclousure

This project was written with AI assistance (Claude, by Anthropic): the decoding scripts,
the firmware and the documentation. All measurements and hardware tests were done on the
real remote and lamp.

## License

MIT, see [LICENSE](LICENSE).
