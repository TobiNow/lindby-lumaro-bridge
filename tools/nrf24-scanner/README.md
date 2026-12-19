# nRF24 scanner (receive side used for decoding)

ESP32-S3 + nRF24L01+PA+LNA. The firmware (`src/`) sweeps and captures at 1 Mbit with
"anchor" addresses (two symbols as a 40-chip address), so the nRF24 delivers 32-byte windows
of the remote's frames. It also contains the older ESP32 Bluetooth® LE radio transmitter (`lamp_tx.cpp`),
which sends only on command. Wiring: [docs/hardware.md](../../docs/hardware.md).

The nRF24 stays useful as an independent "ear" for the nRF52840 transmitter
(`../bridge_console.py` uses it).

## Scripts

Run with the PlatformIO Python (has pyserial): `~/.local/share/uv/tools/platformio/bin/python`.

| Script | Purpose |
|---|---|
| `remote_id.py` | decoder library + button learn / test / quiz |
| `walk_frame.py` | walks the anchor through a frame while a button is held (read all 15 MAC bytes) |
| `freq_scan.py` | 1 MHz scan for the remote's frequencies |
| `tx_pattern.py` | transmit timing per frequency (frames per tap, A/B duration, gaps) |
| `pair_capture.py` | records what happens on air during pairing |
| `lamp_frame.py` | frame/whitening reference for the BLE transmitter |
| `tx_selftest.py`, `lamp_console.py` | tests and console for the ESP32 BLE transmitter |
| `capture_run.py`, `label_run.py`, `source_test.py` | early capture tools |

Logs go to `logs/` (not in git).

## Build / flash

```
pio run -e esp32s3 -t upload
```

## Origin and license

The firmware started from the nRF24 tools of
[lindby-velua-rf-bridge](https://github.com/HenrikBiscuit/lindby-velua-rf-bridge) by HenrikBiscuit
(same wiring, SPI register helpers). That project's MIT license notice is in
[LICENSE-lindby-velua-rf-bridge](LICENSE-lindby-velua-rf-bridge). Everything else in this
repository is under the repository's own MIT license.
