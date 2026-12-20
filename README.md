# Unofficial ESPHome bridge for Lindby Lumaro lights

![License: MIT](https://img.shields.io/badge/license-MIT-blue)

An independent hobby project, **not affiliated with Lindby or Lampenwelt**. See the
[disclaimer](#disclaimer) and the [radio regulations](#radio-regulations) before you build it.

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

Then set up the two boards in one of two ways: **option 1**, the setup wizard, or **option 2**,
by hand with a few commands.

### Option 1: setup wizard (experimental)

The setup wizard [tools/setup-gui](tools/setup-gui) walks you through everything. **You have to
install `git` and a Rust toolchain ([rustup.rs](https://rustup.rs)) first**; the wizard handles
everything else (Python check, ESPHome, compiler). It does:

1. checking that you have every part;
2. checking your computer and installing ESPHome into its own folder;
3. entering your Wi-Fi details;
4. flashing the nRF52840, then the ESP32, one at a time over USB before anything is wired;
5. the wiring;
6. adding the box to Home Assistant and teaching it your remote.

> [!WARNING]
> **Experimental:** the wizard has not been fully tested yet. It is meant for **Linux only** and has
> only been tried on Linux so far. If a step fails, use [option 2: manual setup](#option-2-manual-setup) below.

> [!CAUTION]
> **Never plug a USB cable into the Pro Micro nRF52840 while its RAW pin is wired to the ESP32.**
> Its charging circuit would push up to ~4.2 V into the ESP32's 3.3 V rail. To flash or test the
> Pro Micro over USB, disconnect the RAW wire first (GND and the data wires can stay).

Clone the repository and start the wizard:

```
git clone https://github.com/TobiNow/lindby-lumaro-bridge.git
cd lindby-lumaro-bridge/tools/setup-gui
cargo run --release
```

The first `cargo run` compiles the wizard (a few minutes); later starts are instant. You can
also start the built program directly: `tools/setup-gui/target/release/lumaro-setup`.

### Option 2: manual setup

No wizard and no Rust needed: you install ESPHome and PlatformIO and run the commands below
yourself. Use this if the wizard doesn't work for you. Have all the parts from
[Hardware you need](#hardware-you-need) ready, and flash both boards **before** wiring them. All
commands are run from the repository folder.

Install ESPHome and PlatformIO (once) and clone the repository:

```
pipx install esphome
pipx install platformio
git clone https://github.com/TobiNow/lindby-lumaro-bridge.git
cd lindby-lumaro-bridge
```

Build the nRF52840 transmitter firmware. You can skip this and use the ready-made
`tools/setup-gui/assets/transmitter.uf2` instead.

```
pio run -d firmware/nrf52840-transmitter
```

> [!CAUTION]
> **The Pro Micro must not be wired to the ESP32 while it is plugged in by USB.** Its RAW pin
> would push up to ~4.2 V into the ESP32's 3.3 V rail and can damage it. Flash it before wiring;
> if it is already wired, unplug the Dupont wires first.

Plug the Pro Micro in by USB and tap RST to GND twice quickly. A drive (e.g. `NICENANO`) appears.
Where it is mounted depends on your system (e.g. `/run/media/$USER/NICENANO` or
`/media/$USER/NICENANO`); `lsblk -o NAME,LABEL,MOUNTPOINT` shows it (if it has no mount point, open it once in your file
manager). Copy the firmware onto it,
with that path in place of `<drive>`. The board restarts by itself.

```
cp firmware/nrf52840-transmitter/.pio/build/promicro_nrf52840/firmware.uf2 <drive>/
```

The repository has no `secrets.yaml`, only the template `secrets.example.yaml`. Copy the template
to create your own secrets file (git ignores it), and generate an API key:

```
cp firmware/esphome/secrets.example.yaml firmware/esphome/secrets.yaml
python3 -c "import os,base64;print(base64.b64encode(os.urandom(32)).decode())"
```

Open the file and fill in `wifi_ssid`, `wifi_password` and `api_encryption_key` (the key printed
above; the template's placeholder is invalid, so the build stops until you set it). Keep the key:
Home Assistant needs it, and every later update over Wi-Fi needs it too.

```
nano firmware/esphome/secrets.yaml
```

Plug the ESP32 in by USB (the board's COM port), then build and flash it. The box starts without a
preset remote; you teach it yours later. Put the ESP32's serial port
in place of `<port>`: often `/dev/ttyACM0` or `/dev/ttyUSB0`, and `ls -l /dev/serial/by-id/` shows
which one appeared when you plugged it in. If you leave out `--device <port>`, ESPHome asks you to
pick one.

```
esphome run firmware/esphome/lumaro-bridge.yaml --device <port>
```

If the port can't be opened, add yourself to the serial group (`sudo usermod -aG dialout $USER`
on Ubuntu/Debian, `uucp` on Arch) and log in again. If the upload can't connect, hold BOOT, tap
RST, release BOOT and try again.

Then wire everything as in [Connections](#connections), keeping the caution above in mind. To add
the box to Home Assistant and teach it your remote, see the [ESPHome setup](firmware/esphome/README.md#setup)
and [Use your own remote](#use-your-own-remote). Later updates of the ESP32 can go over Wi-Fi.
They are encrypted with the `api_encryption_key` from your `secrets.yaml`, and the box refuses any
update without that key:

```
esphome run firmware/esphome/lumaro-bridge.yaml --device lumaro-bridge.local
```

### Changing the Wi-Fi settings

The box has no fallback hotspot, web page or captive portal, so nobody nearby can connect to it
or upload firmware through it. To change the Wi-Fi name or password, edit
`firmware/esphome/secrets.yaml` and flash the ESP32 again over USB, as above with
`--device <port>` (or run the setup tool again). The Pro Micro can stay wired for this. If the box
can't reach your Wi-Fi, it keeps retrying; USB is the only way to give it new Wi-Fi settings.

### Upgrading from an earlier version

Version 2.0.0 changes the link between the two boards (see [CHANGELOG.md](CHANGELOG.md)), so
**update both boards**:

1. **The nRF52840:** unplug its Dupont wires (see the caution above), then flash the new
   `firmware.uf2` over USB as described above. It now refuses `power` above 0 dBm, limits the
   air time and needs the new line format from the ESP32.
2. **The ESP32:** over USB, or over Wi-Fi with the command above. Updates over Wi-Fi now
   **require** the key: an ESP32 that still runs the old firmware accepts this one update as
   before, and from then on only encrypted ones.

Until both are updated, the ESP32 sends nothing and shows the reason in the diagnostic
**Transmitter firmware** (and in its log). The learned remotes and the lamp states are kept.

From bridge 2.1.0 on, the ESP32 firmware carries the transmitter firmware and installs it over the
UART by itself when the transmitter runs an older version (transmitter 2.1.0 or later must be on
it already; that one goes on over USB once). Later upgrades then only need the ESP32 update.
Details: [firmware/esphome](firmware/esphome/README.md#transmitter-firmware-update).

### Use your own remote

The box works with the remote that is already paired with your lamp: nothing new is paired. In
Home Assistant press **Lamp 1 learn remote** and tap the lamp's group ON button on your remote
about once a second until **Learn status** says it is learned (details in
[firmware/esphome](firmware/esphome/README.md#teaching-the-box-a-remote)). The diagnostic **Lamp 1 remote**
then shows your remote's ID. The IDs that appear in this repository (e.g. `2EA5`) belong to the
author's remotes and are only examples.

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

### Test setup

| Front | Top, with the wiring |
|---|---|
| ![Test setup from the front: Pro Micro nRF52840 in front, ESP32-S3 behind it, nRF24L01+ with antenna at the back](docs/pictures/test-setup-front.jpg) | ![Test setup from above: jumper wires from the ESP32-S3 to the Pro Micro and to the nRF24L01+](docs/pictures/test-setup-top.jpg) |

The test setup: Pro Micro nRF52840 (transmitter, front left), diymore ESP32-S3 N16R8 (middle) and
nRF24L01+PA+LNA with external antenna (receiver, back), all connected with
female–female jumper wires as drawn below.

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
| [docs/roadmap.md](docs/roadmap.md) | over-the-air updates for the nRF52840: done over the UART from the ESP32; planned: update entity, GitHub releases |
| [CHANGELOG.md](CHANGELOG.md) | versions of both firmwares, upgrade notes |
| [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), [LICENSES/](LICENSES) | third-party components, their licenses and required notices |
| [docs/hardware.md](docs/hardware.md) | boards, wiring, what was ruled out and why |
| [docs/research-log.md](docs/research-log.md) | the full reverse-engineering log with evidence |
| [firmware/nrf52840-transmitter](firmware/nrf52840-transmitter) | PlatformIO firmware, serial console (USB and UART) |
| [firmware/nrf52840-selftest](firmware/nrf52840-selftest) | first flash on a new board: LED, USB/UART echo, SoftDevice and interrupt check (no radio) |
| [firmware/esphome](firmware/esphome) | ESPHome configuration for the ESP32-S3 (Wi-Fi, Home Assistant, nRF24 receiver, lamp slots and learning) |
| [tools/setup-gui](tools/setup-gui) | setup wizard (Rust, egui): parts, flashing both boards, Wi-Fi, wiring, Home Assistant |
| [tools/lumaro_frame.py](tools/lumaro_frame.py) | Python reference of the frame encoding |
| [tools/check_frame.py](tools/check_frame.py) | all PC tests: firmware frame code vs. the Python reference, receive self test, captured frames, the transmitter's command handling and limits, its firmware update, the ESP32's transmit queue and its transmitter update |
| [tools/capture_frames.py](tools/capture_frames.py), [tools/testdata](tools/testdata) | captured remote frames (from the nRF24 logs) as test data |
| [tools/bridge_console.py](tools/bridge_console.py) | test console: drives the nRF52840 while the nRF24 listens |
| [tools/nrf_uart_update.py](tools/nrf_uart_update.py) | updates the nRF52840 transmitter (2.1.0 or later) over a serial line, without the UF2 drive |
| [tools/send_test.py](tools/send_test.py) | send test: `on` / `off` (G2 ON / OFF) etc. from the command line via the nRF52840 |
| [tools/rx_diag.py](tools/rx_diag.py) | receive diagnostics for the nRF52840 (bursts, scan, chips, bletest); result: the nRF52840 cannot receive the remote, the nRF24 does that |
| [tools/nrf24-scanner](tools/nrf24-scanner) | ESP32-S3 + nRF24 research receiver firmware and the decoding scripts (the box itself runs ESPHome) |

## How the protocol was obtained

The protocol was worked out only by **observing the radio signals** of remotes and lamps that the
author owns, with ordinary receivers (nRF24L01+, nRF52840), and by black-box tests: pressing
buttons and sending test frames to the author's own lamp. The remote's case was opened only to read
the markings on its circuit board; no chip was read out, decompiled or modified. **No vendor firmware was read out, decompiled or
copied, and no encryption or access control was bypassed**: the protocol has none, only a
checksum and a CRC. The purpose is interoperability with Home Assistant. The full log of the work
is in [docs/research-log.md](docs/research-log.md).

Use this project only with your own lamps and remotes. The receiver can hear any remote nearby,
and the transmitter can send as any remote ID.

**The lamps' radio protocol has no authentication: anyone within radio range can control the
lamps, with or without this bridge.** The bridge does not add that weakness and cannot fix it.

## Radio regulations

This project **transmits on 2.4 GHz**. You are responsible for operating it lawfully where you live.

- **Germany:** the Bundesnetzagentur's general allocation for short-range devices,
  [Vfg. 91/2025](https://www.bundesnetzagentur.de/Allgemeinzuteilungen), applies. The rest of the EU
  follows Commission Decision 2006/771/EC as amended, with the same limits. For 2400.0–2483.5 MHz
  it allows **10 mW EIRP** for short-range devices of non-specific use, on a non-exclusive basis:
  you must not cause harmful interference and get no protection from it. Use is only allowed with
  radio equipment that meets the Radio Equipment Directive 2014/53/EU (in Germany the FuAG), also
  when you build it yourself; see the allocation's notes.
- **The nRF52840 is the only transmitter of the box.** It sends only on the remote's six
  frequencies (2404–2475 MHz), a few short frames per button press, and the firmware refuses any
  frequency outside 2402–2480 MHz. Its power is **capped at 0 dBm (1 mW)** when the firmware is
  built; the `power` command can only lower it. The cap can be raised at build time, up to the
  chip's +8 dBm (6.3 mW), see [firmware/nrf52840-transmitter](firmware/nrf52840-transmitter#power-cap);
  **if you do, you are responsible for staying within your local limits**. At +8 dBm the limit
  of 10 mW EIRP holds only with an antenna gain of at most 2 dBi, such as the board's own small
  antenna. Don't fit a gain antenna.
- **Air time is limited:** one command is on air for at most 11 s (a 10 s hold), and all commands
  together for at most 300 s in any 10 minutes. The ESP32 also rate-limits presses from Home
  Assistant actions and buttons.
- **The nRF24L01+ (with PA+LNA) only receives.** The firmware never switches it to transmit: no
  auto-acknowledge, no transmit commands, receive mode only, its power setting at the minimum, and
  only channels 2400–2483 MHz.
- **The ESP32-S3 uses Wi-Fi** with the ESP-IDF default Wi-Fi settings of its CE-marked radio module.
- The research tools in [tools/nrf24-scanner](tools/nrf24-scanner) can also transmit with the
  ESP32-S3's Bluetooth® LE radio for experiments; their power is capped at +3 dBm.
- This is a do-it-yourself setup for personal experimentation, **not a product**. It has **no CE,
  FCC or other certification**, and none is claimed.

## Disclaimer

This is an independent hobby project for personal experimentation, not a commercial product. It is
**not affiliated with, endorsed or sponsored by** Lampenwelt GmbH or the LUQOM group (Lindby),
LAMDEN, Espressif Systems, Nordic Semiconductor, Texas Instruments, the Connectivity Standards
Alliance (Zigbee), the Bluetooth SIG, the Open Home Foundation (Home Assistant, ESPHome), or any
other company named in this repository. Lindby, Lumaro and all other product and company names are
trademarks or registered trademarks of their respective owners and are used here only to describe
compatibility. The Bluetooth® word mark is owned by Bluetooth SIG, Inc.; this project only uses a
Bluetooth LE radio mode for experiments and is not Bluetooth qualified.

**No warranty: use at your own risk.** The software, the hardware instructions and the
documentation are provided "as is", without warranty of any kind (see [LICENSE](LICENSE)). Wiring
mistakes can damage the boards. Opening or modifying devices may void their warranty.

## Credits

- Inspired by [lindby-velua-rf-bridge](https://github.com/HenrikBiscuit/lindby-velua-rf-bridge)
  by HenrikBiscuit (MIT), which does the same for the Lindby Velua lamp with an ESP32 and a
  CC2500. The Lumaro remote uses a completely different protocol, so **no code from that project
  is in the transmitter**. The nRF24 scanner in [tools/nrf24-scanner](tools/nrf24-scanner)
  started from that project's nRF24 tools (same wiring and register helpers); its license notice
  is kept there.
- The idea of sending 802.15.4 chips as plain 1 Mbit GFSK comes from the published WazaBee
  research: R. Cayre et al., "WazaBee: attacking Zigbee networks by diverting Bluetooth Low Energy
  chips", IEEE/IFIP DSN 2021.
- The research scanner's capture mode uses Travis Goodspeed's nRF24L01+ promiscuous-mode technique
  ("Promiscuity is the nRF24L01+'s Duty", 2011).
- Third-party libraries in the bundled firmware and their licenses:
  [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## AI disclosure

This project was written with AI assistance (Claude, by Anthropic): the decoding scripts,
the firmware and the documentation. All measurements and hardware tests were done on the
real remote and lamp.

## License

MIT, see [LICENSE](LICENSE): the code, the documentation and the photos. Third-party components
keep their own licenses, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
