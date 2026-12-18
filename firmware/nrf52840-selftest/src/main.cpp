// Self test for a new Pro Micro nRF52840 (nice!nano compatible). Flash this BEFORE the radio
// firmware. It never touches the RADIO.
//
// What it proves:
//   - the UF2 bootloader started our application at 0x26000 (LED blinks, USB serial appears)
//   - a SoftDevice is in flash (info block read directly, no call needed) and is NOT enabled
//   - interrupts reach the application through the MBR/SoftDevice forwarding: USB (USBD), UART
//     (UARTE0) and a hardware timer (TIMER4, 1000 interrupts per second)
//   - Serial1 on P0.08 (RX) / P0.06 (TX), the pins wired to the ESP32 later, with a loopback wire
//
// Use: open the USB serial port at 115200 (e.g. "pio device monitor"). It prints a report at start
// and a status line every 5 s. Put a wire from pin 006 (P0.06, TX) to pin 008 (P0.08, RX) for the
// UART loopback. Type a line + Enter: it is echoed back ("usb echo: ..."). "info" repeats the report.
//
// Expected:
//   softdevice: magic ok, version 6001001 (= 6.1.1), enabled 0 (id / fwid: just recorded)
//   app: vector table at 0x00026000
//   timer4: ~1000 interrupts/s;  uart loopback: got = sent (with the wire), 0 without
#include <Arduino.h>
#include <Adafruit_TinyUSB.h>   // USB serial
#include <nrf_sdm.h>

static const int LED_PIN_NRF = 15;           // P0.15
static const int UART_TX_PIN = 11;           // Arduino pin 11 = P0.06 (Feather pin map)
static const int UART_RX_PIN = 12;           // Arduino pin 12 = P0.08

// SoftDevice info block: MBR (0x1000 bytes) + 0x2000 (nrf_sdm.h: SOFTDEVICE_INFO_STRUCT_OFFSET)
static const uint32_t SD_BASE = 0x1000;
static const uint32_t SD_MAGIC_ADDR = SD_BASE + 0x2000 + 0x04;
static const uint32_t SD_MAGIC_VALUE = 0x51B1E5DB;

extern "C" uint32_t __isr_vector[];          // start of our vector table (linker)

static volatile uint32_t timerTicks = 0;
static uint32_t resetReason = 0;

extern "C" void TIMER4_IRQHandler(void) {
  if (NRF_TIMER4->EVENTS_COMPARE[0]) {
    NRF_TIMER4->EVENTS_COMPARE[0] = 0;
    (void)NRF_TIMER4->EVENTS_COMPARE[0];     // make sure the write is done before returning
    timerTicks++;
  }
}

static void timerStart() {
  NRF_TIMER4->TASKS_STOP = 1;
  NRF_TIMER4->MODE = TIMER_MODE_MODE_Timer;
  NRF_TIMER4->BITMODE = TIMER_BITMODE_BITMODE_32Bit;
  NRF_TIMER4->PRESCALER = 4;                 // 16 MHz / 2^4 = 1 MHz
  NRF_TIMER4->CC[0] = 1000;                  // 1 ms
  NRF_TIMER4->SHORTS = TIMER_SHORTS_COMPARE0_CLEAR_Msk;
  NRF_TIMER4->INTENSET = TIMER_INTENSET_COMPARE0_Msk;
  NVIC_SetPriority(TIMER4_IRQn, 6);
  NVIC_ClearPendingIRQ(TIMER4_IRQn);
  NVIC_EnableIRQ(TIMER4_IRQn);
  NRF_TIMER4->TASKS_CLEAR = 1;
  NRF_TIMER4->TASKS_START = 1;
}

static void printResetReason(uint32_t r) {
  Serial.printf("reset reason: 0x%08lX", r);
  if (!r) Serial.print(" (none set: power-on, or cleared by the bootloader)");
  if (r & POWER_RESETREAS_RESETPIN_Msk) Serial.print(" RESETPIN");
  if (r & POWER_RESETREAS_DOG_Msk) Serial.print(" WATCHDOG");
  if (r & POWER_RESETREAS_SREQ_Msk) Serial.print(" SOFT");
  if (r & POWER_RESETREAS_LOCKUP_Msk) Serial.print(" LOCKUP");
  if (r & POWER_RESETREAS_OFF_Msk) Serial.print(" WAKE_FROM_OFF");
  if (r & POWER_RESETREAS_VBUS_Msk) Serial.print(" VBUS");
  Serial.println();
}

static void report() {
  Serial.println("# nRF52840 SELF TEST (no radio)");
  Serial.printf("chip: part %lX variant %c%c%c%c flash %lu KB ram %lu KB  device id %08lX%08lX\n",
                NRF_FICR->INFO.PART, (char)(NRF_FICR->INFO.VARIANT >> 24), (char)(NRF_FICR->INFO.VARIANT >> 16),
                (char)(NRF_FICR->INFO.VARIANT >> 8), (char)NRF_FICR->INFO.VARIANT, NRF_FICR->INFO.FLASH,
                NRF_FICR->INFO.RAM, NRF_FICR->DEVICEID[1], NRF_FICR->DEVICEID[0]);
  Serial.printf("app: vector table at 0x%08lX (expected 0x00026000), SCB->VTOR 0x%08lX\n",
                (uint32_t)__isr_vector, SCB->VTOR);
  Serial.printf("bootloader version register: 0x%08lX\n", bootloaderVersion);
  uint32_t magic = *(volatile uint32_t *)SD_MAGIC_ADDR;
  if (magic == SD_MAGIC_VALUE) {
    uint8_t enabled = 0;
    sd_softdevice_is_enabled(&enabled);      // safe: a SoftDevice is present
    Serial.printf("softdevice: magic ok, id 0x%04lX, fwid 0x%04X, version %lu, size 0x%lX, enabled %u\n",
                  SD_ID_GET(SD_BASE), SD_FWID_GET(SD_BASE), SD_VERSION_GET(SD_BASE), SD_SIZE_GET(SD_BASE),
                  enabled);
  } else {
    Serial.printf("softdevice: NOT FOUND (magic 0x%08lX) - the radio firmware's build expects S140 6.1.1\n", magic);
  }
  printResetReason(resetReason);
  Serial.println("UART loopback: wire pin 006 (P0.06, TX) to pin 008 (P0.08, RX). Type a line to test USB echo.");
}

void setup() {
  resetReason = NRF_POWER->RESETREAS;
  NRF_POWER->RESETREAS = 0xFFFFFFFF;         // clear (write 1s) so the next reset shows a fresh value
  NRF_P0->DIRSET = 1u << LED_PIN_NRF;
  Serial.begin(115200);
  Serial1.setPins(UART_RX_PIN, UART_TX_PIN);
  Serial1.begin(115200);
  timerStart();
  uint32_t t = millis();
  while (!Serial && millis() - t < 5000) delay(10);
  report();
}

void loop() {
  static uint32_t lastBlink = 0, lastPing = 0, lastStatus = 0, lastTicks = 0, pingSent = 0, pingGot = 0;
  static char usbLine[96], uartLine[64];
  static int usbLen = 0, uartLen = 0;
  uint32_t now = millis();

  if (now - lastBlink >= 500) {              // LED: 1 Hz blink
    lastBlink = now;
    NRF_P0->OUT ^= 1u << LED_PIN_NRF;
  }
  if (now - lastPing >= 1000) {              // UART loopback ping
    lastPing = now;
    Serial1.printf("ping %lu\n", ++pingSent);
  }
  while (Serial1.available()) {
    char c = Serial1.read();
    if (c == '\n') {
      uartLine[uartLen] = 0;
      if (!strncmp(uartLine, "ping ", 5)) pingGot++;
      else Serial.printf("uart rx: %s\n", uartLine);
      uartLen = 0;
    } else if (c != '\r' && uartLen < (int)sizeof uartLine - 1) {
      uartLine[uartLen++] = c;
    }
  }
  while (Serial.available()) {               // USB echo
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (!usbLen) continue;
      usbLine[usbLen] = 0;
      if (!strcmp(usbLine, "info")) report();
      else Serial.printf("usb echo: %s\n", usbLine);
      usbLen = 0;
    } else if (usbLen < (int)sizeof usbLine - 1) {
      usbLine[usbLen++] = c;
    }
  }
  if (now - lastStatus >= 5000) {
    uint32_t ticks = timerTicks;
    uint32_t rate = (ticks - lastTicks) * 1000 / (now - lastStatus ? now - lastStatus : 1);
    Serial.printf("status: up %lu s, timer4 %lu interrupts/s (expect ~1000), uart loopback sent %lu got %lu%s\n",
                  now / 1000, rate, pingSent, pingGot, pingGot ? "" : " (no wire 006-008?)");
    lastTicks = ticks;
    lastStatus = now;
  }
  delay(1);
}
