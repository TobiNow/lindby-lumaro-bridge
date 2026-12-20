#include "board.h"

#include "arduino_fw.h"
#include <stdio.h>

extern "C" uint32_t __isr_vector[];          // start of our vector table = linked application start

namespace board {

static const uint32_t SD_INFO = 0x1000 + 0x2000;   // nrf_sdm.h: MBR_SIZE + SOFTDEVICE_INFO_STRUCT_OFFSET
static const uint32_t SD_MAGIC_VALUE = 0x51B1E5DB;

void wdtStart() {
  if (wdtRunning()) {                        // already running (soft reset from an earlier start)
    wdtFeed();
    return;
  }
  NRF_WDT->CONFIG = (WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos) | (WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos);
  NRF_WDT->CRV = WDT_TIMEOUT_MS * 32768 / 1000 - 1;   // timeout = (CRV + 1) / 32768 s
  NRF_WDT->RREN = WDT_RREN_RR0_Msk;
  NRF_WDT->TASKS_START = 1;
}

bool wdtRunning() { return NRF_WDT->RUNSTATUS & WDT_RUNSTATUS_RUNSTATUS_Msk; }

void wdtFeed() {
  if (wdtRunning()) NRF_WDT->RR[0] = WDT_RR_RR_Reload;
}

SdInfo softdeviceCheck() {
  SdInfo s = {};
  s.appStart = (uint32_t)__isr_vector;
  s.magic = *(volatile uint32_t *)(SD_INFO + 0x04);
  if (s.magic != SD_MAGIC_VALUE) {
    snprintf(s.msg, sizeof s.msg, "no SoftDevice found (magic %08lX); this build needs S140 6.x (app at 0x%05lX)",
             s.magic, s.appStart);
    return s;
  }
  s.size = *(volatile uint32_t *)(SD_INFO + 0x08);
  uint8_t infoSize = *(volatile uint8_t *)(SD_INFO + 0x00);
  s.version = infoSize > 0x14 ? *(volatile uint32_t *)(SD_INFO + 0x14) : 0;
  s.ok = s.size == s.appStart;
  snprintf(s.msg, sizeof s.msg, "SoftDevice version %lu ends at 0x%05lX, app linked at 0x%05lX: %s", s.version,
           s.size, s.appStart, s.ok ? "ok" : "MISMATCH (needs S140 6.x)");
  return s;
}

}  // namespace board
