// LAMP TX - sends Lindby Lumaro remote frames with the ESP32-S3's own Bluetooth LE radio.
//
// Why this works: the remote uses 802.15.4-style DSSS (32 chips per 4-bit symbol) at 1 Mchip/s.
// Seen by a 1 Mbit FSK receiver, every symbol is a fixed 32-bit pattern (documentation.md). BLE 1M is
// 1 Mbit GFSK with modulation index ~0.5, so a BLE packet whose bits are exactly these chip patterns
// sounds like the remote. The bits are put into the AdvData of a BLE 5 extended advertising packet
// (AUX_ADV_IND on a secondary channel). BLE whitens the PDU; we pre-whiten (XOR is its own inverse),
// so the bits on air are the chip stream. BLE sends each byte LSB first, which is handled too.
//
// The remote's frequencies 2404 / 2442 / 2472 MHz are BLE channels 0 / 18 / 33. The host channel
// classification restricts the secondary channels to {txChan, partner} (BLE needs >= 2); packets that
// the controller puts on the partner channel have the wrong whitening and are simply useless.
//
// Frame (MAC bytes, see documentation.md):
//   00 27 AB 0B 29 | ID ID | seq | group | b9 | b10 | sum | b12 | CRC-16 (802.15.4, lo first)
//   sum = (b0 + ... + b10 + 0x9A) & 0xFF
#include <Arduino.h>
#include "lamp_tx.h"

#include "esp_bt.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_hs_hci.h"

static const uint8_t TX_POWER_MAX = 9;   // esp_power_level_t index: -24 + 3 * 9 = +3 dBm

// keep the BLE memory (Arduino releases it at boot unless a BLE library claims it)
extern "C" bool bleInUse(void) { return true; }

TxCfg tx = {
  /*id*/ {0x2E, 0xA5}, /*b12*/ 0xF8, /*seq*/ 0x00,
  /*offset*/ 12, /*chan*/ 0, /*pre*/ 8, /*events*/ 20, /*anon*/ 0, /*power*/ 8, /*eventsA*/ 5,
};

static volatile bool synced = false;
static bool configured = false;
static uint8_t adv[256];
static int advLen = 0;
static uint8_t mac[15];
// A real tap: ~100 ms frames with b10 = code ("A"), then ~400 ms with b10 = 00 ("B"), same seq.
static volatile bool pendingB = false;
static uint8_t pendGroup = 0, pendCode = 0, pendSeq = 0;
static uint8_t lastMap[5] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static uint32_t lastMapMs = 0;
static bool startBurst(uint8_t seq, uint8_t group, uint8_t code, uint8_t b10, uint8_t events, const char *what);

// ---- symbol / chip encoding (same as remote_id.py) ---------------------------------------------
static const uint32_t WORD = 0xC0EF5CD9;
static uint32_t rotl(uint32_t x, int n) { return n ? (x << n) | (x >> (32 - n)) : x; }
static uint32_t symChips(uint8_t n) {
  uint32_t c = rotl(WORD, 4 * ((8 - (n & 7)) % 8));
  return n >= 8 ? ~c : c;
}
static bool flipSet(uint8_t n) { uint8_t m = n & 7; return m >= 2 && m <= 5; }   // 2345ABCD

static uint16_t crcKermit(const uint8_t *d, int n) {
  uint16_t crc = 0;
  for (int i = 0; i < n; i++) {
    crc ^= d[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
  }
  return crc;
}

static uint8_t swapbits(uint8_t a) {
  uint8_t v = 0;
  for (int i = 0; i < 8; i++) if (a & (1 << i)) v |= 0x80 >> i;
  return v;
}

// BLE data whitening (x^7 + x^4 + 1, seeded with the channel index), bits LSB first.
// skip = number of PDU bytes before our data (header + extended header).
static void whiten(uint8_t *d, int n, uint8_t chan, int skip) {
  uint8_t coeff = swapbits(chan) | 2;
  for (int i = -skip; i < n; i++) {
    for (uint8_t m = 1; m; m <<= 1) {
      if (coeff & 0x80) { coeff ^= 0x11; if (i >= 0) d[i] ^= m; }
      coeff <<= 1;
    }
  }
}

static void buildMac(uint8_t group, uint8_t b9, uint8_t b10) {
  const uint8_t hdr[5] = {0x00, 0x27, 0xAB, 0x0B, 0x29};
  memcpy(mac, hdr, 5);
  mac[5] = tx.id[0]; mac[6] = tx.id[1];
  mac[7] = tx.seq; mac[8] = group; mac[9] = b9; mac[10] = b10;
  uint16_t s = 0x9A;
  for (int i = 0; i < 11; i++) s += mac[i];
  mac[11] = s & 0xFF;
  mac[12] = tx.b12;
  uint16_t crc = crcKermit(mac, 13);
  mac[13] = crc & 0xFF; mac[14] = crc >> 8;
}

// MAC -> symbols -> chip bits (time order) -> bytes LSB-first -> pre-whitened AdvData
static void buildAdv() {
  uint8_t sym[64];
  int ns = 0;
  for (int i = 0; i < tx.pre; i++) sym[ns++] = 0;
  sym[ns++] = 0x7; sym[ns++] = 0xA;          // SFD A7, low nibble first
  sym[ns++] = 0xF; sym[ns++] = 0x0;          // PHR 0x0F = 15 bytes
  for (int i = 0; i < 15; i++) { sym[ns++] = mac[i] & 0x0F; sym[ns++] = mac[i] >> 4; }
  sym[ns++] = 0;                             // one extra symbol: fixes the last chip of the CRC symbol
  advLen = 0;
  for (int i = 0; i < ns; i++) {
    uint32_t c = symChips(sym[i]);
    if (i + 1 < ns && flipSet(sym[i]) != flipSet(sym[i + 1])) c ^= 1;
    // 32 chips, first chip = bit 31; BLE byte j carries time bits 8j..8j+7 with the first bit in bit 0
    for (int byte = 0; byte < 4; byte++) {
      uint8_t v = 0;
      for (int b = 0; b < 8; b++) if (c & (1u << (31 - (8 * byte + b)))) v |= 1 << b;
      adv[advLen++] = v;
    }
  }
  whiten(adv, advLen, tx.chan, tx.offset);
}

// ---- NimBLE -------------------------------------------------------------------------------------
static int gapEvent(struct ble_gap_event *ev, void *arg) {
  if (ev->type == BLE_GAP_EVENT_ADV_COMPLETE) {
    if (pendingB) {
      pendingB = false;
      startBurst(pendSeq, pendGroup, pendCode, 0x00, tx.events, "B");
    } else {
      Serial.printf("# tx done (reason %d)\n", ev->adv_complete.reason);
    }
  }
  return 0;
}
static void onSync() { synced = true; }
static void hostTask(void *) { nimble_port_run(); nimble_port_freertos_deinit(); }

static uint8_t partner(uint8_t ch) { return ch == 0 ? 18 : 0; }

static bool applyConfig() {
  if (!synced) { Serial.println("# tx: BLE not ready"); return false; }
  ble_gap_ext_adv_stop(0);
  if (configured) { ble_gap_ext_adv_remove(0); configured = false; }

  uint8_t map[5] = {0};
  uint8_t chs[2] = {tx.chan, partner(tx.chan)};
  for (uint8_t c : chs) map[c / 8] |= 1 << (c % 8);
  int rc = 0;
  if (memcmp(map, lastMap, 5) != 0) {          // HCI: at most one channel classification per second
    while (millis() - lastMapMs < 1100) delay(20);
    rc = ble_hs_hci_set_chan_class(map);
    if (rc) Serial.printf("# tx: set_chan_class rc=%d\n", rc);
    else { memcpy(lastMap, map, 5); lastMapMs = millis(); }
  }

  // never above +3 dBm (index 9): stays below 10 mW EIRP (BNetzA Vfg. 91/2025, band 57a), also with antenna gain
  if (tx.power > TX_POWER_MAX) tx.power = TX_POWER_MAX;
  esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, (esp_power_level_t)tx.power);
  esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, (esp_power_level_t)tx.power);

  struct ble_gap_ext_adv_params p;
  memset(&p, 0, sizeof p);
  p.connectable = 0; p.scannable = 0; p.legacy_pdu = 0; p.directed = 0;
  p.anonymous = tx.anon; p.include_tx_power = 0;
  p.itvl_min = p.itvl_max = BLE_GAP_ADV_ITVL_MS(20);
  p.primary_phy = BLE_HCI_LE_PHY_1M; p.secondary_phy = BLE_HCI_LE_PHY_1M;
  p.tx_power = -24 + 3 * tx.power; p.sid = 0; p.own_addr_type = BLE_OWN_ADDR_PUBLIC; p.channel_map = 0;
  int8_t selected = 0;
  rc = ble_gap_ext_adv_configure(0, &p, &selected, gapEvent, nullptr);
  if (rc) { Serial.printf("# tx: ext_adv_configure rc=%d\n", rc); return false; }
  configured = true;
  return true;
}

void txInit() {
  esp_err_t e = nimble_port_init();
  if (e != ESP_OK) { Serial.printf("# tx: nimble_port_init failed %d\n", e); return; }
  ble_hs_cfg.sync_cb = onSync;
  nimble_port_freertos_init(hostTask);
  for (int i = 0; i < 300 && !synced; i++) delay(10);
  Serial.printf("# tx: BLE %s\n", synced ? "ready" : "NOT ready");
  if (synced) applyConfig();
}

void txReconfigure() { applyConfig(); }

static void printHex(const uint8_t *d, int n) { for (int i = 0; i < n; i++) Serial.printf("%02X", d[i]); }

static int chanMHz(uint8_t i) { return i <= 10 ? 2404 + 2 * i : i <= 36 ? 2428 + 2 * (i - 11) : i == 37 ? 2402 : i == 38 ? 2426 : 2480; }

void txStatus() {
  Serial.printf("# tx id %02X%02X b12 %02X  seq %02X  offset %u  chan %u (%u MHz)  pre %u  events A %u + B %u  anon %u  power %d dBm\n",
                tx.id[0], tx.id[1], tx.b12, tx.seq, tx.offset, tx.chan, chanMHz(tx.chan),
                tx.pre, tx.eventsA, tx.events, tx.anon, -24 + 3 * tx.power);
}

void txDump(uint8_t group, uint8_t code) {
  buildMac(group, code, code);
  buildAdv();
  Serial.print("# mac "); printHex(mac, 15); Serial.println();
  Serial.printf("# adv %d ", advLen); printHex(adv, advLen); Serial.println();
}

static bool startBurst(uint8_t seq, uint8_t group, uint8_t code, uint8_t b10, uint8_t events, const char *what) {
  uint8_t keep = tx.seq;
  tx.seq = seq;
  buildMac(group, code, b10);
  tx.seq = keep;
  buildAdv();
  ble_gap_ext_adv_stop(0);
  struct os_mbuf *om = os_msys_get_pkthdr(advLen, 0);
  if (!om) { Serial.println("# tx: no mbuf"); return false; }
  os_mbuf_append(om, adv, advLen);
  int rc = ble_gap_ext_adv_set_data(0, om);
  if (rc) { Serial.printf("# tx: set_data rc=%d\n", rc); return false; }
  rc = ble_gap_ext_adv_start(0, 0, events);
  if (rc) { Serial.printf("# tx: start rc=%d\n", rc); return false; }
  Serial.printf("# TX %s seq %02X group %u code %02X b10 %02X  mac ", what, seq, group, code, b10);
  printHex(mac, 15);
  Serial.printf("  (%u events, chan %u, offset %u)\n", events, tx.chan, tx.offset);
  return true;
}

// One "tap": eventsA frames of type A (b10 = code), then events frames of type B (b10 = 00).
bool txSend(uint8_t group, uint8_t code) {
  if (!configured && !applyConfig()) return false;
  pendGroup = group; pendCode = code; pendSeq = tx.seq;
  pendingB = tx.eventsA > 0;
  bool ok = tx.eventsA > 0 ? startBurst(tx.seq, group, code, code, tx.eventsA, "A")
                           : startBurst(tx.seq, group, code, 0x00, tx.events, "B");
  if (!ok) pendingB = false;
  tx.seq++;
  return ok;
}
