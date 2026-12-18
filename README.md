# Lindby Lumaro remote bridge

Goal: control a **Lindby Lumaro** track-light system from Home Assistant by sending the same
2.4 GHz frames as its original 31-button remote (Art.-No. 10027013, PCB "LAMDEN Lighting
CCT+RGB-31Key").

```
Home Assistant --Wi-Fi--> ESP32-S3 (ESPHome) --UART--> nRF52840 ))) 2.4 GHz ))) lamp
```

## Status

| Part | State |
|---|---|
| Protocol | fully decoded: 802.15.4-style DSSS at 1 Mchip/s, 6 frequencies, frame layout, checksum (band-dependent), CRC, all 31 button codes, transmit timing ([docs/protocol.md](docs/protocol.md)) |
| nRF52840 transmitter + receiver | written and compiles, frame code tested on the PC against captured remote frames; waiting for the board ([firmware/nrf52840-transmitter](firmware/nrf52840-transmitter)); first flash: [self test](firmware/nrf52840-selftest) |
| Lamp reacts | not yet. An earlier ESP32 Bluetooth transmitter sent correct frames, but far too few and only on even MHz |
| ESPHome / Home Assistant | running on the ESP32-S3 and connected to Home Assistant: one light per group with brightness and colour-temperature sliders, the remote's other buttons, state sync from the original remote, manual correction. Tested with a simulated transmitter so far ([firmware/esphome](firmware/esphome)) |
| Pairing a new remote ID | backlog |

## Hardware and wiring

### Parts

| Part | Notes |
|---|---|
| ESP32-S3 board | Wi-Fi + ESPHome. Used here: diymore ESP32-S3 N16R8; any ESP32 with Wi-Fi and a free UART works (adjust the pins) |
| Pro Micro nRF52840 | the radio. nice!nano clone, also sold as "SuperMini nRF52840", with UF2 bootloader |
| 4 jumper wires | female–female (Dupont) |
| USB-C power supply + cable | 5 V, 1 A is plenty |
| Box | optional |

The nRF24L01+ module from the research is **not** needed for the bridge. It's only the test
receiver ([tools/nrf24-scanner](tools/nrf24-scanner)).

### Connections

ESP32-S3 on the left (only the pins used are drawn, not their positions on the board), Pro Micro
nRF52840 on the right as seen from the component side with USB at the top (real pin order).
Arrows show the direction; only the four marked pins (●) on the Pro Micro need header pins.

```
          Home Assistant
                ▲
                ┊ Wi-Fi
                ▼
  ┌────────────────────────────┐            ┌───[ USB-C ]───┐
  │     ESP32-S3 (ESPHome)     │       B-   │ o           o │  B+
  │                    GPIO 18 ●◄───────────│ ●  006  RAW ● │◄───┐  3V3 → RAW
  │                    GPIO 17 ●───────────►│ ●  008  GND o │    │
  │                        GND ●────────────│ ●  GND  RST o │    │
  │                        3V3 ●──┐         │ o  GND  VCC o │    │
  └─────────────┬──────────────┘  │         │ o  017  031 o │    │
                │ USB-C           │         │ o  020  029 o │    │
                │                 │         │ o  022  002 o │    │
         USB power supply         │         │ o  024  115 o │    │
                                  │         │ o  100  113 o │    │
                                  │         │ o  011  111 o │    │
                                  │         │ o  104  010 o │    │
                                  │         │ o  106  009 o │    │
                                  │         └──[ antenna ]──┘    │
                                  └──────────────────────────────┘
                                                   )))
                                         2.4 GHz to the lamp, and
                                         from the original remote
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

- **Never plug USB into the Pro Micro while RAW is wired to the ESP32.** Its charging circuit
  would then try to charge the "battery" and push up to ~4.2 V into the ESP32's 3.3 V rail. To
  flash or test the Pro Micro over USB, disconnect the RAW wire first (GND and the data wires can
  stay).
- Don't feed power into the Pro Micro's **VCC** pin: it's a 3.3 V **output** of its regulator,
  switched off when P0.13 is low.
- Alternative: give the Pro Micro its own USB cable from the same power supply and leave the RAW
  wire out (GND stays connected).

## Layout

| Path | Content |
|---|---|
| [docs/protocol.md](docs/protocol.md) | the protocol, short and clean |
| [docs/hardware.md](docs/hardware.md) | boards, wiring, what was ruled out and why |
| [docs/research-log.md](docs/research-log.md) | the full reverse-engineering log with evidence |
| [firmware/nrf52840-transmitter](firmware/nrf52840-transmitter) | PlatformIO firmware, serial console (USB and UART) |
| [firmware/nrf52840-selftest](firmware/nrf52840-selftest) | first flash on a new board: LED, USB/UART echo, SoftDevice and interrupt check (no radio) |
| [firmware/esphome](firmware/esphome) | ESPHome configuration for the ESP32-S3 (Wi-Fi, Home Assistant) |
| [tools/lumaro_frame.py](tools/lumaro_frame.py) | Python reference of the frame encoding |
| [tools/check_frame.py](tools/check_frame.py) | all PC tests: firmware frame code vs. the Python reference, receive self test, captured frames |
| [tools/capture_frames.py](tools/capture_frames.py), [tools/testdata](tools/testdata) | captured remote frames (from the nRF24 logs) as test data |
| [tools/bridge_console.py](tools/bridge_console.py) | test console: drives the nRF52840 while the nRF24 listens |
| [tools/nrf24-scanner](tools/nrf24-scanner) | ESP32-S3 + nRF24 receive firmware and the decoding scripts |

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
