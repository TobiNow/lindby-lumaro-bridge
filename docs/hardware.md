# Hardware

## Transmitter: Pro Micro nRF52840

A nice!nano-compatible clone ("Pro Micro nRF52840", "SuperMini nRF52840"), chip marked
`N52840 QIAAD0`, ceramic chip antenna, 32 MHz crystal, USB-C, UF2 bootloader.

- Only USB is needed for the first tests (power + serial console).
- LED: P0.15 (lights while sending).
- For the Home Assistant box: UART to the ESP32-S3 (nRF52840 TX = 006 / P0.06 → ESP GPIO 18,
  RX = 008 / P0.08 ← ESP GPIO 17), GND, and ESP 3V3 on RAW. Only these 4 pins need to be soldered.
- Power pins (seller's pinout): **B+ and RAW = "BATTERY+"** (Li-ion input, ~3.0–4.2 V, with a
  charger; jumper "BOOST" raises the charge current from 100 to 300 mA). 3.3 V on RAW = a nearly
  empty cell, within range. **VCC = 3.3 V output**, switched off when P0.13 is low; not an input.
  **Never connect the Pro Micro's USB while RAW is fed from the ESP32** (the charger would push
  ~4.2 V into the ESP32's 3.3 V rail). Details: [README.md](../README.md#hardware-and-wiring).

Why the nRF52840: its radio sends raw 1 Mbit GFSK with BLE modulation (h = 0.5), on any
MHz (including 2407 / 2445 / 2475, which BLE can't use), up to 255 bytes per packet, without
whitening or CRC, back to back. That is exactly what the remote's signal looks like to an FSK
receiver.

## Receiver: ESP32-S3 + nRF24L01+PA+LNA

Used for all the decoding work, and now the receiver of the Home Assistant box: with ESPHome it
hears the original remotes and the box's own frames ([firmware/esphome](../firmware/esphome)).
Research firmware and scripts: [tools/nrf24-scanner](../tools/nrf24-scanner).

| nRF24 | ESP32-S3 |
|---|---|
| VCC | 3V3 (directly; the board's 5 V pin is off while its IN-OUT jumper is open) |
| GND | GND |
| CE | GPIO 9 |
| CSN | GPIO 10 |
| MOSI | GPIO 11 |
| SCK | GPIO 12 |
| MISO | GPIO 13 |
| IRQ | GPIO 14 |

## Tried and ruled out

| Hardware | Why not |
|---|---|
| nRF24L01+ as transmitter | max. 32 + 5 bytes per packet (the frame needs 168), ≥ 130 µs gaps |
| nRF52840 as receiver | hears the remote's energy (bursts at −45…−32 dBm) and ordinary BLE fine, but never syncs on the remote's frames in any mode, sync pattern or bit order (no alternating preamble; possibly frequency/rate tolerance). The nRF24 receives instead |
| ESP32-S3 Bluetooth® LE radio (BLE 5 extended advertising) | works on air (decoded by the nRF24), but only even MHz, ~1 frame per 40 ms, about half on the wrong channel; the lamp did not react |
| ESP32-C6 / H2, Zigbee dongles, CC2531 | standard 802.15.4 at 2 Mchip/s only |
| CC2500 | max. 500 kBaud |
