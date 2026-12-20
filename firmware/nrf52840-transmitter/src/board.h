// Board-level checks and the watchdog (hardware; the PC tests use a stub, test/stub/board_stub.cpp).
#pragma once
#include <stdint.h>

#include "fwupdate.h"

namespace board {

// Watchdog, ~4 s. Started once in setup(); fed in loop(), in every burst and in the long receive
// diagnostics. It cannot be stopped once started (only a reset does), and it keeps running through
// a soft reset, e.g. into the UF2 bootloader; the Adafruit nRF52 bootloader feeds it in its main
// loop ("Feed all Watchdog just in case application enable it", bootloader.c), so double-tap reset
// and the USB drive keep working. Runs while the CPU sleeps, pauses while a debugger halts it.
constexpr uint32_t WDT_TIMEOUT_MS = 4000;
void wdtStart();
void wdtFeed();
bool wdtRunning();

// SoftDevice check: the application is linked to start where S140 6.x ends (0x26000). Reads the
// SoftDevice info block (MBR 0x1000 + 0x2000): magic number, size (= end of the SoftDevice) and
// version. ok = false: transmitting is refused; msg says why (also when ok).
struct SdInfo {
  bool ok;
  uint32_t magic, size, version, appStart;
  char msg[120];
};
SdInfo softdeviceCheck();

// Flash for the firmware update (fwupdate.h): NVMC directly (the SoftDevice is never enabled).
fwupdate::Flash &flash();
// Copies the verified image from the staging area over the application and restarts the chip.
// Runs from RAM with interrupts off and does not return. Only call after fwupdate's checks.
void install(uint32_t size);

}  // namespace board
