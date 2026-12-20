# Changelog

Both firmwares have their own version: the nRF52840 transmitter (`ver`, `txlimit.h`) and the
ESP32 bridge (`esphome: project: version` in `gen_yaml.py`). The bridge checks the transmitter's
UART protocol at start.

## nRF52840 transmitter 2.1.0 (2026-12-20): update over the UART

The ESP32 bridge stays at 2.0.0 (it works with transmitter 2.1.0; UART protocol unchanged, 2).

- Firmware update over the serial line: `fw info | begin | data | end | install | abort`
  (`src/fwupdate.h`). The image goes into a staging area first and is checked whole (CRC-32,
  vector table, image descriptor: board, version, TX power cap not above the running one) before
  the firmware is replaced. The copy runs from RAM; an interruption leaves the board in its UF2
  bootloader (USB recovery). Sending is refused while an update is open.
- Every build carries an image descriptor (board, version, power cap, protocols).
- `ver` ends in `fwupdate 1`.
- `tools/nrf_uart_update.py`: sends a UF2 or BIN over a serial port (USB or the UART).
- Install 2.1.0 once over USB; later versions can come over the UART.
- `tools/setup-gui/assets/transmitter.uf2`: SHA-256
  `0a95b62e645412ee0dfb75a42e891bbdc4f09e4c760049bce3de1fdc4427cb18` (same toolchain as 2.0.0).

## 2.0.0 (2026-12-20): security and robustness fixes

**Upgrade: flash both boards** (UART line format changed, see README → "Upgrading from an
earlier version"). Learned remotes and lamp states are kept.

### nRF52840 transmitter 2.0.0 (UART protocol 2)
- TX power **capped at 0 dBm** at build time (`LUMARO_TX_POWER_CAP_DBM`), over USB and UART.
- Air time: at most 11 s per command (`err airtime`) and 300 s per sliding 600 s for all
  commands; a command that doesn't fit is refused before anything is sent (`err busy … retry N ms`).
- One line per press from the ESP32: `send/hold … SEQ*XX` (counter + checksum); errors carry
  `seq`. New `ver` command.
- Overlong lines (> 159 characters) are refused as a whole instead of being cut and executed.
- Watchdog (~4 s) and timeouts on every radio/clock wait (radio reset, `err radio timeout`).
  The UF2 bootloader feeds the watchdog, so double-tap reset still works.
- SoftDevice check at start: with a SoftDevice that does not end at 0x26000 nothing is sent.
- Strict number parsing (no `0x`, `+`, spaces); `rxcfg` with too many settings is an error.
- Diagnostic receive: the buffer is copied while the radio is idle (no torn reads).
- USB output never blocks the UART answers (a PC that keeps the port open without reading).
- Removed unused code; builds with `-Wall -Wextra` and no warnings; PlatformIO platform,
  framework and compiler pinned.
- `tools/setup-gui/assets/transmitter.uf2`: SHA-256
  `0c473bc5b28f0d1c8b01ecd6857fa27fa3d8278ecdbd8545e6ef4bfa2edbf0b9`
  (blocks 0x26000–0x3A100, nordicnrf52 11.1.0, framework-arduinoadafruitnrf52 1.10700.0,
  toolchain-gccarmnoneeabi 1.70201.0).

### ESP32 bridge 2.0.0 (ESPHome ≥ 2026.12.1)
- **Updates over Wi-Fi are encrypted and require the API key** (`ota: encryption: {}`);
  before, a plain upload without key was accepted.
- **Captive portal and fallback hotspot removed** (the portal allowed firmware uploads over the
  hotspot). Wi-Fi changes go over USB. `fallback_password` is no longer used and can be deleted
  from `secrets.yaml` (an unused entry does no harm).
- One transmit queue for buttons, actions and the planner; the next press only after `ok`/`err`
  or a timeout; `err busy` is retried. Air-time token bucket in front of buttons and actions.
- Checks the transmitter's UART protocol (`ver`); sends nothing to a mismatching firmware;
  new diagnostic **Transmitter firmware**.
- Counters: synced to flash after each burst of sends; `seq_boot_offset` 2 → 32. Not yet known
  whether the lamp checks counters; if it does, the original remote may be ignored for up to 32
  presses after a bridge reboot (to be verified in the lamp test).
- "Simulate transmitter" and "Simulated line" only with `debug: "true"`.
- `default_remote_id` is `0x0000` (all slots unlearned); logger level `INFO` (`log_level`).

## 1.0.0 (2026-12-19)
- First public version.
