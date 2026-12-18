# Hardware

## Transmitter: Pro Micro nRF52840

A nice!nano-compatible clone ("Pro Micro nRF52840", "SuperMini nRF52840"), chip marked
`N52840 QIAAD0`, ceramic chip antenna, 32 MHz crystal, USB-C, UF2 bootloader.

- Only USB is needed for the first tests (power + serial console).
- LED: P0.15 (lights while sending).
- Later, for the Home Assistant box: UART to the ESP32-S3 (pins still to be chosen, e.g.
  P0.06 / P0.08), GND, and 3.3 V or 5 V supply. Only these pins need to be soldered.

Why the nRF52840: its radio sends raw 1 Mbit GFSK with BLE modulation (h = 0.5), on any
MHz (including 2407 / 2445 / 2475, which BLE can't use), up to 255 bytes per packet, without
whitening or CRC, back to back. That is exactly what the remote's signal looks like to an FSK
receiver.

## Test receiver: ESP32-S3 + nRF24L01+PA+LNA

Used for all the decoding work; it stays the "ear" for checking what the nRF52840 sends.
Firmware and scripts: [tools/nrf24-scanner](../tools/nrf24-scanner).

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
| ESP32-S3 Bluetooth (BLE 5 extended advertising) | works on air (decoded by the nRF24), but only even MHz, ~1 frame per 40 ms, about half on the wrong channel; the lamp did not react |
| ESP32-C6 / H2, Zigbee dongles, CC2531 | standard 802.15.4 at 2 Mchip/s only |
| CC2500 | max. 500 kBaud |
