# Third-party notices

This project's own work (code, documentation, photos) is MIT-licensed (see [LICENSE](LICENSE)).
This file lists the third-party components it contains, bundles or builds on, with their
licenses and the notices those licenses require. Full license texts are in [LICENSES/](LICENSES).

## 1. Code adapted into this repository

### lindby-velua-rf-bridge (HenrikBiscuit)

- Source: https://github.com/HenrikBiscuit/lindby-velua-rf-bridge
- License: MIT. Notice: [tools/nrf24-scanner/LICENSE-lindby-velua-rf-bridge](tools/nrf24-scanner/LICENSE-lindby-velua-rf-bridge)
  (Copyright (c) 2026 HenrikBiscuit).
- Used in: `tools/nrf24-scanner/src/main.cpp` and `tools/nrf24-scanner/backup/main_scanner_only.cpp`.
  The SPI register helpers and the wiring are adapted from its `tools/nrf24-button-recorder`.

No other third-party source code is copied into this repository.

## 2. Bundled binary: `tools/setup-gui/assets/transmitter.uf2`

This is the compiled nRF52840 transmitter firmware ([firmware/nrf52840-transmitter](firmware/nrf52840-transmitter)).
The setup wizard copies it onto the board. It contains **only the application**
(flash 0x26000–0x38B00): **no Nordic SoftDevice and no bootloader**, which stay on the board as
shipped.

**Rebuilding / relinking (LGPL-2.1 section 6):** the complete source of the application is in
this repository. It is built with PlatformIO (`pio run` in `firmware/nrf52840-transmitter`),
platform `nordicnrf52` 11.1.0, which pulls the exact library versions below. You can rebuild it
with a modified version of any of these libraries and flash your own `firmware.uf2` instead.
The same firmware is embedded in the setup wizard when it is built (`tools/setup-gui`).

**Source offer for the LGPL part:** every GitHub release that carries `transmitter.uf2` or a built
setup wizard also carries the complete source archive of Adafruit_nRF52_Arduino 1.7.0
(`Adafruit_nRF52_Arduino-1.7.0.tar.gz`, the exact source of the LGPL-2.1 library linked into the
firmware), next to the binaries. The link above points to the same tag.

Linked into the binary:

| Component | Version | Copyright | License |
|---|---|---|---|
| Adafruit nRF52 Arduino core: core, `SPI` library, Feather nRF52840 variant, linker script | 1.7.0 (PlatformIO `framework-arduinoadafruitnrf52` 1.10700.0) | Arduino LLC; Sandeep Mistry; Adafruit Industries | **LGPL-2.1-or-later**, [LICENSES/LGPL-2.1.txt](LICENSES/LGPL-2.1.txt). Source: https://github.com/adafruit/Adafruit_nRF52_Arduino/tree/1.7.0 |
| Adafruit nRF52 core utilities (`AdaCallback`, `utilities`) | 1.7.0 | Adafruit Industries | BSD-3-Clause (text below) |
| Adafruit TinyUSB Arduino / TinyUSB | 3.6.0 | Ha Thach (tinyusb.org), Ha Thach for Adafruit Industries | MIT (text below) |
| FreeRTOS kernel | V10.0.1 | Amazon.com, Inc. or its affiliates | MIT (text below) |
| Nordic nrfx and nRF MDK headers | as in the core above | Nordic Semiconductor ASA | BSD-3-Clause (text below) |
| Nordic SoftDevice S140 6.1.1 API headers (only the interface, not the SoftDevice) | 6.1.1 | Nordic Semiconductor ASA | Nordic 5-clause license (text below); use with Nordic ICs only |
| Arm CMSIS Core headers | 5.7.0 (`core_cm4.h` V5.1.1) | Arm Limited | Apache-2.0, [LICENSES/Apache-2.0.txt](LICENSES/Apache-2.0.txt) |
| GCC runtime (libgcc, libstdc++) and newlib C library | GNU Arm Embedded Toolchain 7.2.1 | Free Software Foundation; newlib authors | libgcc/libstdc++: GPL-3.0 with the GCC Runtime Library Exception (no obligations for the compiled program); newlib: BSD-style licenses, https://sourceware.org/newlib/COPYING.NEWLIB |

### MIT License (TinyUSB, Adafruit TinyUSB Arduino, FreeRTOS)

```
Copyright (c) 2019 Ha Thach (tinyusb.org)
Copyright (c) 2019 Ha Thach for Adafruit Industries
Copyright (C) 2017 Amazon.com, Inc. or its affiliates.  All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### BSD-3-Clause (Nordic nrfx / MDK)

```
Copyright (c) 2017 - 2020, Nordic Semiconductor ASA
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from this
   software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

### BSD-3-Clause (Adafruit nRF52 core utilities)

```
Software License Agreement (BSD License)

Copyright (c) 2018, Adafruit Industries (adafruit.com)
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:
1. Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.
3. Neither the name of the copyright holders nor the
names of its contributors may be used to endorse or promote products
derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS ''AS IS'' AND ANY
EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER BE LIABLE FOR ANY
DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### Nordic 5-clause license (SoftDevice S140 6.1.1 API headers)

```
Copyright (c) 2015 - 2018, Nordic Semiconductor ASA
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form, except as embedded into a Nordic
   Semiconductor ASA integrated circuit in a product or a software update for
   such product, must reproduce the above copyright notice, this list of
   conditions and the following disclaimer in the documentation and/or other
   materials provided with the distribution.

3. Neither the name of Nordic Semiconductor ASA nor the names of its
   contributors may be used to endorse or promote products derived from this
   software without specific prior written permission.

4. This software, with or without modification, must only be used with a
   Nordic Semiconductor ASA integrated circuit.

5. Any software provided in binary form under this license must not be reverse
   engineered, decompiled, modified and/or disassembled.

THIS SOFTWARE IS PROVIDED BY NORDIC SEMICONDUCTOR ASA "AS IS" AND ANY EXPRESS
OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY, NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL NORDIC SEMICONDUCTOR ASA OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT
OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## 3. Built from source on your computer (not distributed here)

These are downloaded and compiled on your machine; this repository contains none of their code
or binaries.

| Component | Used by | License |
|---|---|---|
| ESPHome 2026.12.1 | ESP32-S3 box (`firmware/esphome`), installed by you or by the setup wizard from PyPI | Python code: MIT; C++ runtime: GPL-3.0. Our YAML and headers (MIT) are compiled together with ESPHome's GPL-3.0 runtime, so a **distributed ESP32 firmware binary is GPL-3.0 as a whole**. Its components (ESP-IDF: Apache-2.0; libsodium: ISC; noise-c: MIT; others) are listed by ESPHome. |
| Adafruit nRF52 Arduino core 1.7.0 (and the libraries in section 2) | `firmware/nrf52840-transmitter`, `firmware/nrf52840-selftest` | see section 2 |
| Arduino-ESP32 (PlatformIO `framework-arduinoespressif32` 4.40000.0) with ESP-IDF and NimBLE | research scanner `tools/nrf24-scanner` | Arduino core: LGPL-2.1; ESP-IDF and NimBLE: Apache-2.0 |
| PlatformIO (platforms `nordicnrf52` 11.1.0, `espressif32` 9.0.0) | build tool | Apache-2.0 |
| `uf2conv.py` (Microsoft), from the Adafruit core package | called by `firmware/nrf52840-transmitter/make_uf2.py` | MIT |
| pyserial | the Python tools in `tools/` | BSD-3-Clause |
| Rust crates of the setup wizard (`tools/setup-gui`) | wizard, built with `cargo` | 278 crates in a Linux build, all permissive or with a permissive option. Besides MIT / Apache-2.0: MPL-2.0 (`serialport`, [LICENSES/MPL-2.0.txt](LICENSES/MPL-2.0.txt)), Unicode-3.0 (ICU crates), BSD-3-Clause (`tiny-skia`), BSD-2-Clause (`arrayref`), ISC (`libloading`), Zlib (`foldhash`), OFL-1.1 and Ubuntu Font Licence 1.0 (egui's bundled fonts). Full list: [tools/setup-gui/THIRD_PARTY_CRATES.md](tools/setup-gui/THIRD_PARTY_CRATES.md). A distributed wizard binary would have to include these licenses (e.g. generated with `cargo about`). |

## 4. Ideas and published research (no code copied)

- **WazaBee**: R. Cayre, F. Galtier, G. Auriol, V. Nicomette, M. Kaâniche, G. Marconato,
  "WazaBee: attacking Zigbee networks by diverting Bluetooth Low Energy chips", IEEE/IFIP DSN 2021.
  It is the source of the idea of sending 802.15.4-style chips as plain 1 Mbit GFSK, used by the
  nRF52840 transmitter and the ESP32 BLE experiment (`tools/nrf24-scanner/src/lamp_tx.cpp`).
- **Travis Goodspeed, "Promiscuity is the nRF24L01+'s Duty"** (2011): receiving unknown packets
  with the nRF24L01+ by using a preamble-like address and no CRC, used by the research scanner's
  capture mode.
- **lindby-velua-rf-bridge** (HenrikBiscuit): the overall approach (an ESP32 + radio bridging a
  Lindby lamp remote to Home Assistant), see section 1.

## 5. Trademarks

Lindby, Lumaro, LAMDEN, Espressif, ESP32, Nordic Semiconductor, nRF, Zigbee, Bluetooth, Home
Assistant, ESPHome, Texas Instruments, CC2500, Arduino, Adafruit, PlatformIO and all other names
are trademarks of their respective owners, used here only to describe compatibility. See the
disclaimer in the [README](README.md#disclaimer).
