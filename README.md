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
| Protocol | fully decoded: 802.15.4-style DSSS at 1 Mchip/s, 6 frequencies, frame layout, checksum, CRC, all 31 button codes, transmit timing ([docs/protocol.md](docs/protocol.md)) |
| nRF52840 transmitter + receiver | written and compiles, frame code tested on the PC; waiting for the board ([firmware/nrf52840-transmitter](firmware/nrf52840-transmitter)) |
| Lamp reacts | not yet. An earlier ESP32 Bluetooth transmitter sent correct frames, but far too few and only on even MHz |
| ESPHome / Home Assistant | planned |
| Pairing a new remote ID | backlog |

## Layout

| Path | Content |
|---|---|
| [docs/protocol.md](docs/protocol.md) | the protocol, short and clean |
| [docs/hardware.md](docs/hardware.md) | boards, wiring, what was ruled out and why |
| [docs/research-log.md](docs/research-log.md) | the full reverse-engineering log with evidence |
| [firmware/nrf52840-transmitter](firmware/nrf52840-transmitter) | PlatformIO firmware, serial console |
| [tools/lumaro_frame.py](tools/lumaro_frame.py) | Python reference of the frame encoding |
| [tools/check_frame.py](tools/check_frame.py) | checks the firmware's frame code against the Python reference, plus a receive self test |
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
