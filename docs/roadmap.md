# Roadmap

## Over-the-air updates for the nRF52840 transmitter

Goal: update the transmitter without opening the box or unplugging the RAW wire. Home Assistant
talks only to the ESP32; the ESP32 sends the new firmware to the nRF52840 over the existing UART.
The ESP32 itself is still built locally with your own `secrets.yaml` and updated over Wi-Fi with
ESPHome, as today.

**Method (checked against the bootloader source, see the research log, 2026-12-20):** the
bootloader can't take an update over the UART pins, and it has no "install on next start" bank. So
the transmitter firmware updates itself: it receives the image into spare flash, checks it, and
copies it into place from RAM. The bootloader is never touched, so a USB double-tap on reset with
the UF2 always recovers the board.

### Phase 1: UART update (nRF52840 + ESP32)

Status: steps 1–4 are done: the nRF52840 side in transmitter 2.1.0 (`fw` commands, PC tool
`tools/nrf_uart_update.py`), the ESP32 side in bridge 2.1.0 (built-in image, automatic update when
it is newer, see the ESPHome README). Open: the hardware tests of step 5 over the real UART.

1. Transfer protocol: `fw begin <size> <crc32> <version>`, numbered chunks with their own CRC,
   ack and retry, abort on timeout. Image header with magic, board, version and size; wrong or
   oversized images are refused. PC tests like `tools/check_frame.py`.
2. nRF52840 firmware: `version` command; receive into a staging area (0x80000, outside the
   running app); check the whole image; copy from RAM with the vector-table page erased first and
   written last, so an interrupted copy leaves the board in the bootloader instead of a broken app;
   restart. Send commands are refused during an update. Radio limits (0 dBm default, 2402–2480 MHz)
   stay in every image.
3. One last USB flash to install the update-capable firmware.
4. ESP32: the nRF52840 image is built into the ESPHome firmware; an update routine sends it with
   retries and pauses lamp commands meanwhile.
5. Tests: normal update to a test version; unplugged mid-transfer, corrupted chunk and wrong image
   (old firmware must keep running); power loss during the copy (board must come up in the
   bootloader); lamp control afterwards.

### Phase 2: manual update from Home Assistant

1. Done in bridge 2.1.0: **Transmitter firmware** (version), **Transmitter update** (status, also
   names the built-in version), **Transmitter update progress**, and the button **Install built-in
   transmitter firmware**, which only works while **Allow transmitter update** is on (2 minutes).
2. Later: a native update entity, so the transmitter appears under **Settings → Updates** with
   Install and progress. It compares the running version with the one in the ESP32 build, so no
   internet is needed.
3. Docs: update procedure, USB recovery as the fallback.

### Phase 3, later: GitHub releases

1. GitHub Actions builds the firmware on a version tag and attaches it to the release with a
   manifest (version, checksum) and the Adafruit_nRF52_Arduino source archive (LGPL).
2. The ESP32 never contacts GitHub. Home Assistant learns about new releases (e.g. the GitHub
   integration) and, for the transmitter, fetches the image and hands it to the ESP32 on the local
   network. The transmitter image contains no secrets, so this needs no generic ESP32 firmware.
3. ESP32 updates from GitHub stay optional: they would need a generic firmware (Wi-Fi via the setup
   hotspot, a per-device API key) and are only worth it with many non-technical users.
4. Security: 2FA on the GitHub account, releases only by hand, no automatic installs.
