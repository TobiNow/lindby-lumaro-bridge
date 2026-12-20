// Simulated nRF52840 flash for the update tests: 1 MB of NOR flash (erase = 0xFF per 4 KB page, a
// write can only clear bits), the bootloader settings page, the UICR bootloader address.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

#include "../../src/fwupdate.h"

struct SimFlash : fwupdate::Flash {
  std::vector<uint8_t> mem = std::vector<uint8_t>(0x100000, 0xFF);
  uint32_t uicrBootloader = fwupdate::BOOTLOADER_START;
  uint32_t end = 0x3A0AC;                     // end of the "running" firmware
  bool sdOn = false, failErase = false;
  int erases = 0, writes = 0, badWrites = 0;

  SimFlash() { setSettings(0x0001, 0x0000); }
  void setSettings(uint16_t bank0, uint16_t crc) {
    uint8_t s[4] = {(uint8_t)bank0, (uint8_t)(bank0 >> 8), (uint8_t)crc, (uint8_t)(crc >> 8)};
    memcpy(&mem[fwupdate::BL_SETTINGS], s, 4);
  }
  const uint8_t *read(uint32_t a) override {
    if (a == fwupdate::UICR_BOOTLOADER) return (const uint8_t *)&uicrBootloader;
    if (a >= mem.size()) { fprintf(stderr, "SIM: read outside flash %X\n", a); abort(); }
    return &mem[a];
  }
  bool erasePage(uint32_t a) override {
    if (a % fwupdate::PAGE || a + fwupdate::PAGE > mem.size()) abort();
    if (failErase) return false;
    memset(&mem[a], 0xFF, fwupdate::PAGE);
    erases++;
    return true;
  }
  void writeWord(uint32_t a, uint32_t w) {
    if (a % 4 || a + 4 > mem.size()) abort();
    uint32_t old;
    memcpy(&old, &mem[a], 4);
    if ((old & w) != w) badWrites++;           // a bit would have to go 0 -> 1: needs an erase first
    old &= w;
    memcpy(&mem[a], &old, 4);
    writes++;
  }
  bool writeWords(uint32_t a, const uint32_t *w, int n) override {
    if (a < fwupdate::STAGE_START || a + 4u * n > fwupdate::STAGE_END) { fprintf(stderr, "SIM: write outside stage\n"); abort(); }
    for (int i = 0; i < n; i++) writeWord(a + 4 * i, w[i]);
    return true;
  }
  uint32_t appEnd() override { return end; }
  bool softdeviceEnabled() override { return sdOn; }
  uint32_t word(uint32_t a) { uint32_t w; memcpy(&w, &mem[a], 4); return w; }
};

// fwupdate::copyImage operations on the simulation; stops (power cut) after `budget` operations
struct SimOps {
  SimFlash &f;
  long budget;
  bool cut = false;
  bool step() {
    if (budget-- <= 0) cut = true;
    return !cut;
  }
  void erase(uint32_t a) { if (step()) f.erasePage(a); }
  void write(uint32_t a, uint32_t w) { if (step()) f.writeWord(a, w); }
  uint32_t read(uint32_t a) { return f.word(a); }
  void feed() {}
};
