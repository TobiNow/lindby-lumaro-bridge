# nRF52840 self test

The first thing to flash on a new Pro Micro nRF52840. It never uses the radio. It shows that the
toolchain, the application start address and the interrupts work before the radio firmware
([../nrf52840-transmitter](../nrf52840-transmitter)) goes on.

What it does:

- blinks the LED on P0.15 at 1 Hz;
- echoes every line typed on USB serial (`usb echo: ...`); `info` repeats the report;
- sends `ping N` on Serial1 (TX = pin 006 / P0.06) every second and counts what comes back on
  RX = pin 008 / P0.08. **Loopback test:** put a wire from 006 to 008;
- at start, prints the chip ID, where the vector table is, the bootloader version register, the
  SoftDevice info block (read straight from flash, so a board without SoftDevice reports it instead
  of crashing), whether the SoftDevice is enabled, and the reset reason;
- every 5 s prints the TIMER4 interrupt rate (expected ~1000/s) and the loopback count.

## Build and flash

```
cd firmware/nrf52840-selftest
pio run
```

Then double-tap reset (RST to GND twice quickly) and copy `.pio/build/promicro_nrf52840/firmware.uf2`
onto the drive that appears. Open the USB serial port at 115200 baud (e.g. `pio device monitor`).

## Expected report

```
# nRF52840 SELF TEST (no radio)
chip: part 52840 variant AAD0 flash 1024 KB ram 256 KB  device id ...
app: vector table at 0x00026000 (expected 0x00026000), SCB->VTOR 0x...
bootloader version register: 0x...
softdevice: magic ok, id 0x..., fwid 0x..., version 6001001, size 0x..., enabled 0
reset reason: ...
status: up 5 s, timer4 1000 interrupts/s (expect ~1000), uart loopback sent 5 got 5
```

Pass when: the LED blinks, USB echo works, the SoftDevice is found with version 6001001
(= 6.1.1; version = major × 1000000 + minor × 1000 + patch; id and fwid are just recorded)
and `enabled 0`, the vector table is at 0x00026000, TIMER4 shows ~1000/s, and with the wire the
loopback counts match (without the wire `got 0`).

If the SoftDevice is missing or has another version, stop: the radio firmware is built for S140
6.1.1 (application at 0x26000).
