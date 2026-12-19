// nRF24L01+ receiver on the ESP32-S3 (ESP-IDF), for lumaro-bridge.yaml. Receive only: the nRF24
// never transmits (sending is done by the nRF52840).
// A FreeRTOS task polls the radio (~1 ms), decodes each packet into 8 symbol nibbles
// (lumaro_rx::decode) and puts it into a queue; the ESPHome loop takes the windows from there and
// gives them to lumaro_rx::Logic. Address changes (anchors) come from the loop via set_addresses().
// Setup as in the nRF24 scanner that heard the remote (tools/nrf24-scanner): 1 Mbit/s, CRC off,
// no auto-ack, 5-byte addresses (= 40 chips of the frame), 32-byte payload, pipes 0 and 1.
// The radio is checked every 2 s and set up again if it lost its configuration (power dip).
// RX only by design (German/EU 2.4 GHz rules; the PA+LNA module could transmit far above 10 mW):
// auto-ack off (EN_AA = 0, CRC off, so no ACK can ever be sent), no TX command is ever written
// (W_TX_PAYLOAD / W_ACK_PAYLOAD), CONFIG is only 0x00 or 0x03 (PRIM_RX), the channel is limited to
// 2400-2483 MHz and RF_PWR is set to its minimum (-18 dBm) as a fail-safe.
#pragma once
#include <cstring>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lumaro_rx.h"

namespace nrf24 {

static const char *const TAG = "nrf24";

class Radio {
 public:
  // pins: SPI (SCK, MISO, MOSI, CSN), CE; channel = MHz - 2400
  bool begin(int sck, int miso, int mosi, int csn, int ce, int channel) {
    if (channel < 0 || channel > 83) {               // only 2400-2483 MHz
      ESP_LOGE(TAG, "channel %d outside 0-83 (2400-2483 MHz), receiver not started", channel);
      return false;
    }
    ce_ = (gpio_num_t) ce;
    ch_ = channel;
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << ce;
    io.mode = GPIO_MODE_OUTPUT;
    gpio_config(&io);
    gpio_set_level(ce_, 0);
    spi_bus_config_t bus = {};
    bus.sclk_io_num = sck;
    bus.miso_io_num = miso;
    bus.mosi_io_num = mosi;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 64;
    if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED) != ESP_OK) {
      ESP_LOGE(TAG, "SPI bus init failed");
      return false;
    }
    spi_device_interface_config_t dev = {};
    dev.clock_speed_hz = 4000000;
    dev.mode = 0;
    dev.spics_io_num = csn;
    dev.queue_size = 1;
    if (spi_bus_add_device(SPI2_HOST, &dev, &spi_) != ESP_OK) {
      ESP_LOGE(TAG, "SPI device add failed");
      return false;
    }
    queue_ = xQueueCreate(48, sizeof(lumaro_rx::Window));
    lock_ = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(&Radio::task_entry, "nrf24rx", 4096, this, 5, nullptr, 0);
    return true;
  }

  // anchors (on-air order, 5 bytes each) for pipes 0 and 1; n = 0..2. Thread-safe.
  void set_addresses(const uint8_t addr[2][5], int n) {
    xSemaphoreTake(lock_, portMAX_DELAY);
    memcpy(want_addr_, addr, sizeof want_addr_);
    want_n_ = n;
    want_ver_++;
    xSemaphoreGive(lock_);
  }

  bool pop(lumaro_rx::Window &w) { return queue_ && xQueueReceive(queue_, &w, 0) == pdTRUE; }
  bool ok() const { return ok_; }                    // radio answers with the expected setup
  uint32_t packets() const { return packets_; }
  uint8_t config_reg() const { return cfg_reg_; }
  uint8_t rf_setup_reg() const { return rf_reg_; }

 private:
  // RF_DR 1 Mbit/s, RF_PWR = 00 (-18 dBm, lowest), bit 0 = LNA gain on clones (ignored by the nRF24L01+)
  static constexpr uint8_t RF_SETUP = 0x01;
  static void task_entry(void *p) { static_cast<Radio *>(p)->task(); }

  uint8_t xfer(uint8_t cmd, const uint8_t *tx, uint8_t *rx, int n) {
    uint8_t t[34] = {0xFF}, r[34] = {0};
    memset(t, 0xFF, sizeof t);
    t[0] = cmd;
    if (tx) memcpy(t + 1, tx, n);
    spi_transaction_t tr = {};
    tr.length = 8 * (n + 1);
    tr.tx_buffer = t;
    tr.rx_buffer = r;
    spi_device_polling_transmit(spi_, &tr);
    if (rx) memcpy(rx, r + 1, n);
    return r[0];                                     // STATUS
  }
  uint8_t read_reg(uint8_t reg) {
    uint8_t v;
    xfer(reg & 0x1F, nullptr, &v, 1);
    return v;
  }
  void write_reg(uint8_t reg, uint8_t v) { xfer(0x20 | (reg & 0x1F), &v, nullptr, 1); }
  void write_addr(uint8_t reg, const uint8_t air[5]) {
    uint8_t r[5];                                    // the register holds the on-air address LSByte first
    for (int i = 0; i < 5; i++) r[i] = air[4 - i];
    xfer(0x20 | reg, r, nullptr, 5);
  }

  void configure() {
    gpio_set_level(ce_, 0);
    write_reg(0x00, 0x00);
    write_reg(0x01, 0x00);                           // no auto-ack
    write_reg(0x04, 0x00);                           // no retries
    write_reg(0x06, RF_SETUP);                       // 1 Mbit/s, RF_PWR -18 dBm (never transmits anyway)
    write_reg(0x05, ch_);
    write_reg(0x1C, 0x00);
    write_reg(0x1D, 0x00);
    write_reg(0x03, 0x03);                           // 5-byte addresses
    int n = cur_n_;
    if (n >= 1) { write_addr(0x0A, cur_addr_[0]); write_reg(0x11, 32); }
    if (n >= 2) { write_addr(0x0B, cur_addr_[1]); write_reg(0x12, 32); }
    write_reg(0x02, n >= 2 ? 0x03 : n == 1 ? 0x01 : 0x00);
    write_reg(0x00, 0x03);                           // PWR_UP + PRIM_RX, CRC off
    vTaskDelay(pdMS_TO_TICKS(5));
    xfer(0xE2, nullptr, nullptr, 0);                 // flush RX
    write_reg(0x07, 0x70);
    cfg_reg_ = read_reg(0x00);
    rf_reg_ = read_reg(0x06);
    ok_ = cfg_reg_ == 0x03 && (rf_reg_ & 0xFE) == (RF_SETUP & 0xFE);
    if (n) gpio_set_level(ce_, 1);
  }

  void task() {
    uint32_t seen_ver = 0;
    int64_t last_check = 0;
    for (;;) {
      if (want_ver_ != seen_ver) {
        xSemaphoreTake(lock_, portMAX_DELAY);
        seen_ver = want_ver_;
        memcpy(cur_addr_, want_addr_, sizeof cur_addr_);
        cur_n_ = want_n_;
        xSemaphoreGive(lock_);
        configure();
      }
      int64_t now = esp_timer_get_time();
      if (now - last_check > 2000000) {
        last_check = now;
        cfg_reg_ = read_reg(0x00);
        rf_reg_ = read_reg(0x06);
        bool good = cfg_reg_ == 0x03 && (rf_reg_ & 0xFE) == (RF_SETUP & 0xFE);
        if (!good) {
          if (ok_) ESP_LOGW(TAG, "nRF24 lost its setup (CONFIG %02X RF_SETUP %02X), setting it up again", cfg_reg_, rf_reg_);
          configure();
        }
      }
      uint8_t st = xfer(0xFF, nullptr, nullptr, 0);   // NOP -> STATUS
      if (st != 0xFF && (st & 0x40)) {
        for (int k = 0; k < 3; k++) {
          int pipe = (st >> 1) & 0x07;
          if (pipe > 1) break;
          uint8_t pay[32];
          xfer(0x61, nullptr, pay, 32);
          bool zero = true;
          for (uint8_t b : pay) zero &= b == 0;
          if (!zero) {                               // all-zero payloads = power trouble, not data
            lumaro_rx::Window w;
            w.pipe = pipe;
            w.ms = (uint32_t)(now / 1000);
            lumaro_rx::decode(cur_addr_[pipe][4], pay, w.nib);
            xQueueSend(queue_, &w, 0);
            packets_++;
          }
          if (read_reg(0x17) & 0x01) break;           // RX FIFO empty
          st = xfer(0xFF, nullptr, nullptr, 0);
        }
        write_reg(0x07, 0x40);
      }
      vTaskDelay(1);
    }
  }

  spi_device_handle_t spi_ = nullptr;
  gpio_num_t ce_ = GPIO_NUM_NC;
  int ch_ = 75;
  QueueHandle_t queue_ = nullptr;
  SemaphoreHandle_t lock_ = nullptr;
  volatile uint32_t want_ver_ = 0;
  uint8_t want_addr_[2][5] = {};
  int want_n_ = 0;
  uint8_t cur_addr_[2][5] = {};
  int cur_n_ = 0;
  volatile bool ok_ = false;
  volatile uint32_t packets_ = 0;
  volatile uint8_t cfg_reg_ = 0, rf_reg_ = 0;
};

inline Radio radio;
inline lumaro_rx::Logic logic;        // receive logic (anchors, presses, learning), used by the ESPHome loop

}  // namespace nrf24
