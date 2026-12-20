#include "board.h"

#include "arduino_fw.h"
#include <nrf_sdm.h>
#include <stdio.h>

extern "C" uint32_t __isr_vector[];          // start of our vector table = linked application start
extern "C" uint32_t __etext[], __data_start__[], __data_end__[];   // linker: end of code, initialised data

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

// ---- flash (firmware update) ---------------------------------------------------------------------
static void nvmcWait() {
  while (!NRF_NVMC->READY) {}
}

namespace {
struct NvmcFlash : fwupdate::Flash {
  const uint8_t *read(uint32_t addr) override { return (const uint8_t *)addr; }
  bool erasePage(uint32_t addr) override {
    if (addr < fwupdate::STAGE_START || addr >= fwupdate::STAGE_END || addr % fwupdate::PAGE) return false;
    wdtFeed();
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
    nvmcWait();
    NRF_NVMC->ERASEPAGE = addr;              // the CPU stalls ~85 ms (it runs from flash)
    nvmcWait();
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
    nvmcWait();
    wdtFeed();
    return true;
  }
  bool writeWords(uint32_t addr, const uint32_t *w, int n) override {
    if (addr < fwupdate::STAGE_START || addr + 4u * n > fwupdate::STAGE_END || addr % 4 || n < 0) return false;
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen;
    nvmcWait();
    for (int i = 0; i < n; i++) {
      *(volatile uint32_t *)(addr + 4u * i) = w[i];
      nvmcWait();
    }
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
    nvmcWait();
    return true;
  }
  uint32_t appEnd() override {
    return (uint32_t)__etext + ((uint32_t)__data_end__ - (uint32_t)__data_start__);
  }
  bool softdeviceEnabled() override {
    uint8_t en = 1;
    return sd_softdevice_is_enabled(&en) != NRF_SUCCESS || en;   // unknown counts as enabled
  }
};
NvmcFlash nvmc;

// Flash operations for fwupdate::copyImage inside ramInstall: only register accesses, all inlined.
struct RamOps {
  __attribute__((always_inline)) void wait() { while (!NRF_NVMC->READY) {} }
  __attribute__((always_inline)) void erase(uint32_t a) {
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
    wait();
    NRF_NVMC->ERASEPAGE = a;
    wait();
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
    wait();
  }
  __attribute__((always_inline)) void write(uint32_t a, uint32_t w) {
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen;
    wait();
    *(volatile uint32_t *)a = w;
    wait();
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
    wait();
  }
  __attribute__((always_inline)) uint32_t read(uint32_t a) { return *(volatile const uint32_t *)a; }
  __attribute__((always_inline)) void feed() { NRF_WDT->RR[0] = WDT_RR_RR_Reload; }
};

// Runs from RAM (section .datafwinstall: the linker script puts *(.data*) into RAM, copied at startup;
// not ".data.x", which the assembler would flag as non-executable): while it overwrites the application,
// nothing in flash may run. No calls (checked in the disassembly, see README), interrupts off.
__attribute__((section(".datafwinstall"), noinline, used, optimize("no-tree-loop-distribute-patterns")))
void ramInstall(uint32_t dst, uint32_t src, uint32_t size) {
  RamOps o;
  fwupdate::copyImage(o, dst, src, size);
  SCB->AIRCR = (0x5FAUL << SCB_AIRCR_VECTKEY_Pos) | SCB_AIRCR_SYSRESETREQ_Msk;
  __DSB();
  for (;;) {}
}
}  // namespace

fwupdate::Flash &flash() { return nvmc; }

void install(uint32_t size) {
  if (size < fwupdate::MIN_IMAGE || size > fwupdate::MAX_IMAGE) return;
  __disable_irq();
  NRF_RADIO->TASKS_DISABLE = 1;
  void (*volatile fn)(uint32_t, uint32_t, uint32_t) = ramInstall;   // a long call into RAM
  fn(fwupdate::APP_START, fwupdate::STAGE_START, size);
}

}  // namespace board
