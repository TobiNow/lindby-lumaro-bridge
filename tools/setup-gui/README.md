# lumaro-setup: setup wizard (Linux, experimental)

> Not fully tested yet. Meant for Linux only, and only tried on Linux so far.

A small GUI that takes you from a box of parts to a working bridge in Home Assistant, one step
at a time:

1. **Parts**: a checklist of what you need.
2. **Computer**: checks for Python 3.11+ with `venv`, access to USB serial ports (group `dialout`,
   or `uucp` on Arch) and disk space, then installs ESPHome (version 2026.12.1, the one the
   firmware is tested with) into its own folder. If something is missing, it shows the command to run.
3. **Wi-Fi**: Wi-Fi name and password. It also generates a Home Assistant encryption key (also
   required for updates over Wi-Fi). It is kept for later runs, so Home Assistant keeps working
   when you flash again. To change the Wi-Fi later, run the tool again and flash over USB. Saving starts the ESP32 build in the background.
4. **Flash nRF52840**: plug in only the Pro Micro and tap RST to GND twice. The tool finds the
   UF2 drive and checks for SoftDevice S140 6.1.1. It then copies the built-in transmitter
   firmware and asks the board over USB whether it runs (`dump`, which only prints and sends nothing).
5. **Flash ESP32**: plug in only the ESP32 (port COM), pick its port and flash. **Check Wi-Fi**
   restarts it and reads its log until it reports an IP address. If it doesn't answer, the tool
   explains the BOOT/RST sequence.
6. **Wiring**: the diagram and a tick list of all 12 wires, with the safety notes.
7. **Home Assistant**: adding the device, the encryption key (copy button) and how to teach the
   box your remote.

Both boards are flashed **before** anything is wired, one at a time on USB.

## What it changes on your computer

Everything goes into `~/.local/share/lumaro-setup/` (or `$XDG_DATA_HOME/lumaro-setup/`):

| Path | Content |
|---|---|
| `venv/` | Python environment with ESPHome |
| `platformio/` | compiler and ESP-IDF that ESPHome downloads on the first build (about 1 GB) |
| `build/` | the firmware sources, `secrets.yaml` (Wi-Fi password and keys, mode 600) and ESPHome's build folder |

Delete the folder to remove all of it. Nothing is installed system-wide, and the tool never
runs `sudo` itself.

## Differences to building by hand

- All four lamp slots start **unlearned** (`-s default_remote_id 0x0000`, also the YAML's
  default since 2.0.0).
- The ESP32 firmware is the one in [firmware/esphome](../../firmware/esphome), built into
  the binary at compile time.

## Build

Needs Rust (1.85+):

```
cd tools/setup-gui && cargo run --release
```

The transmitter firmware built into the binary is taken from `LUMARO_UF2=/path/to/firmware.uf2`
if set. Otherwise it comes from a PlatformIO build (`pio run` in
[firmware/nrf52840-transmitter](../../firmware/nrf52840-transmitter)) if there is one, and
otherwise from the committed copy `assets/transmitter.uf2`. After changing the transmitter, run
`pio run` and copy the new `firmware.uf2` to `assets/transmitter.uf2`, so a fresh clone gets it too.
Tests (no hardware): `cargo test`.

The binary needs no extra libraries apart from a normal desktop (Wayland or X11). Serial ports are
found through `/dev/serial/by-id`, without libudev.

## Files

| File | Content |
|---|---|
| `src/main.rs` | the wizard pages |
| `src/sys.rs` | checks of the computer, data folder |
| `src/esphome.rs` | ESPHome venv, project files, compile and upload |
| `src/secrets.rs` | `secrets.yaml` (quoting, key generation) |
| `src/uf2.rs` | finding the UF2 drive, flashing and checking the nRF52840 |
| `src/serial.rs` | serial ports, `dump` check, reading the ESP32's Wi-Fi status |
| `src/job.rs` | background jobs with a live log |
| `assets/wiring.txt` | the wiring diagram (same as in the main README) |
| `assets/transmitter.uf2` | built nRF52840 transmitter firmware, used when there is no PlatformIO build |

## License

The wizard's own code is MIT, like the rest of the project ([LICENSE](../../LICENSE)).

A built `lumaro-setup` binary is **not only MIT code**: it embeds `assets/transmitter.uf2`, the
nRF52840 firmware, which links the Adafruit nRF52 core (LGPL-2.1-or-later) and other libraries
under MIT, BSD-3-Clause and Nordic licenses, and it statically links 278 Rust crates (MIT, Apache-2.0,
BSD, ISC, Zlib, Unicode-3.0, MPL-2.0 for `serialport`, and OFL-1.1 plus the Ubuntu Font
Licence for egui's built-in fonts). If you hand a built binary to
anyone, ship it together with:

- [THIRD_PARTY_NOTICES.md](../../THIRD_PARTY_NOTICES.md) and the license texts in [LICENSES/](../../LICENSES),
- [THIRD_PARTY_CRATES.md](THIRD_PARTY_CRATES.md) (the crate list with licenses),
- the source of Adafruit_nRF52_Arduino 1.7.0, or a written offer for it (see the notices).

Building it yourself from this repository needs none of this.
