#include "fwupdate.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "txlimit.h"

namespace fwupdate {

// kept in every build (referenced by the update code); "fw end" finds it in a new image
const ImageInfo IMAGE_INFO = {MAGIC0,
                              MAGIC1,
                              LUMARO_TX_BOARD,
                              LUMARO_TX_FW_VERSION,
                              txlimit::TX_POWER_CAP_DBM,
                              (uint32_t)txlimit::PROTO_VERSION,
                              (uint32_t)UPDATE_PROTO,
                              ~MAGIC0};
static_assert(sizeof(LUMARO_TX_FW_VERSION) <= sizeof(ImageInfo::version), "version too long");

uint32_t crc32(const uint8_t *d, uint32_t n, uint32_t crc) {
  crc = ~crc;
  for (uint32_t i = 0; i < n; i++) {
    crc ^= d[i];
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

uint16_t crc16(const uint8_t *d, uint32_t n) {
  uint16_t crc = 0xFFFF;
  for (uint32_t i = 0; i < n; i++) {
    crc ^= (uint16_t)(d[i] << 8);
    for (int k = 0; k < 8; k++) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

static uint32_t word(const uint8_t *p) { uint32_t w; memcpy(&w, p, 4); return w; }

const ImageInfo *findInfo(const uint8_t *img, uint32_t size) {
  if (size < sizeof(ImageInfo)) return nullptr;
  for (uint32_t o = 0; o + sizeof(ImageInfo) <= size; o += 4) {
    if (word(img + o) != MAGIC0 || word(img + o + 4) != MAGIC1) continue;
    if (word(img + o + offsetof(ImageInfo, magic2)) != ~MAGIC0) continue;
    return (const ImageInfo *)(img + o);
  }
  return nullptr;
}

// ---- parsing (strict: only the digits of the base, a fixed number of them) ----------------------
static bool hexN(const char *s, int minD, int maxD, uint32_t &v) {
  if (!s) return false;
  int n = (int)strlen(s);
  if (n < minD || n > maxD) return false;
  v = 0;
  for (int i = 0; i < n; i++) {
    char c = s[i];
    int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (d < 0) return false;
    v = v << 4 | (uint32_t)d;
  }
  return true;
}

static bool dec(const char *s, uint32_t lo, uint32_t hi, uint32_t &v) {
  if (!s) return false;
  int n = (int)strlen(s);
  if (n < 1 || n > 7) return false;
  v = 0;
  for (int i = 0; i < n; i++) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + (uint32_t)(s[i] - '0');
  }
  return v >= lo && v <= hi;
}

static bool versionOk(const char *s) {
  if (!s) return false;
  int n = (int)strlen(s);
  if (n < 1 || n >= (int)sizeof(ImageInfo::version)) return false;
  for (int i = 0; i < n; i++) {
    char c = s[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '.' || c == '-' || c == '+')) return false;
  }
  return true;
}

// ---- checks -------------------------------------------------------------------------------------
const char *Updater::blocked() {
  if (f_.appEnd() > STAGE_START) return "running firmware overlaps the staging area";
  if (f_.softdeviceEnabled()) return "SoftDevice enabled";
  if (word(f_.read(UICR_BOOTLOADER)) != BOOTLOADER_START) return "unexpected bootloader address";
  const uint8_t *s = f_.read(BL_SETTINGS);
  uint16_t bank0 = (uint16_t)(s[0] | s[1] << 8), crc = (uint16_t)(s[2] | s[3] << 8);
  if (bank0 != 0x0001) return "bootloader: no valid-app flag, update over USB";
  if (crc != 0) return "bootloader CRC check on, update over USB";
  return nullptr;
}

const char *Updater::checkImage() {
  const uint8_t *img = f_.read(STAGE_START);
  if (crc32(img, size_) != crc_) return "CRC-32 of the image does not match";
  uint32_t sp = word(img), reset = word(img + 4);
  if (sp <= RAM_START || sp > RAM_END || (sp & 3)) return "no vector table (initial stack pointer not in RAM)";
  if (!(reset & 1) || (reset & ~1u) < APP_START || (reset & ~1u) >= APP_START + size_)
    return "no vector table (reset handler outside the image)";
  const ImageInfo *in = findInfo(img, size_);
  if (!in) return "no image descriptor: not an update-capable transmitter firmware";
  if (!memchr(in->board, 0, sizeof in->board) || strcmp(in->board, IMAGE_INFO.board))
    return "built for another board";
  if (!memchr(in->version, 0, sizeof in->version) || strcmp(in->version, version_))
    return "version in the image differs from fw begin";
  if (in->updateProto < 1) return "the image cannot be updated over the UART";
  if (in->powerCapDbm > IMAGE_INFO.powerCapDbm) return "the image has a higher TX power cap (update over USB)";
  return nullptr;
}

// ---- commands -----------------------------------------------------------------------------------
void Updater::info(char *r, int n) {
  const uint8_t *s = f_.read(BL_SETTINGS);
  const char *why = blocked();
  char state[64];
  if (st_ == RECEIVING) snprintf(state, sizeof state, "receiving %s %lu/%lu", version_, (unsigned long)next_,
                                 (unsigned long)size_);
  else if (st_ == VERIFIED) snprintf(state, sizeof state, "verified %s", version_);
  else snprintf(state, sizeof state, "idle");
  snprintf(r, n,
           "ok fw info update %d board %s fw %s app %05lX-%05lX stage %05lX max %lu chunk %d bl %05lX "
           "settings %02X%02X/%02X%02X sd %s state %s: %s%s",
           UPDATE_PROTO, IMAGE_INFO.board, IMAGE_INFO.version, (unsigned long)APP_START, (unsigned long)f_.appEnd(),
           (unsigned long)STAGE_START, (unsigned long)MAX_IMAGE, CHUNK, (unsigned long)word(f_.read(UICR_BOOTLOADER)),
           s[1], s[0], s[3], s[2], f_.softdeviceEnabled() ? "on" : "off", state, why ? "blocked, " : "ok",
           why ? why : "");
}

Action Updater::begin(char *sz, char *c, char *v, char *r, int n) {
  st_ = IDLE;
  uint32_t size, crc;
  if (!dec(sz, MIN_IMAGE, MAX_IMAGE, size) || !hexN(c, 8, 8, crc) || !versionOk(v)) {
    snprintf(r, n, "err fw begin SIZE(decimal %lu-%lu) CRC32(8 hex) VERSION", (unsigned long)MIN_IMAGE,
             (unsigned long)MAX_IMAGE);
    return Action::NONE;
  }
  if (const char *why = blocked()) { snprintf(r, n, "err fw begin: %s", why); return Action::NONE; }
  uint32_t pages = (size + PAGE - 1) / PAGE, erased = 0;
  for (uint32_t p = 0; p < pages; p++) {
    uint32_t a = STAGE_START + p * PAGE;
    const uint8_t *q = f_.read(a);
    bool empty = true;
    for (uint32_t i = 0; i < PAGE && empty; i += 4) empty = word(q + i) == 0xFFFFFFFF;
    if (empty) continue;
    if (!f_.erasePage(a)) { snprintf(r, n, "err fw begin: erasing %05lX failed", (unsigned long)a); return Action::NONE; }
    erased++;
    for (uint32_t i = 0; i < PAGE; i += 4)
      if (word(f_.read(a) + i) != 0xFFFFFFFF) {
        snprintf(r, n, "err fw begin: %05lX not empty after erasing", (unsigned long)a);
        return Action::NONE;
      }
  }
  size_ = size;
  crc_ = crc;
  next_ = prevOff_ = prevLen_ = 0;
  strcpy(version_, v);
  st_ = RECEIVING;
  snprintf(r, n, "ok fw begin size %lu crc %08lX version %s chunk %d pages %lu erased %lu", (unsigned long)size,
           (unsigned long)crc, v, CHUNK, (unsigned long)pages, (unsigned long)erased);
  return Action::NONE;
}

Action Updater::data(char *o, char *h, char *c, char *r, int n) {
  uint32_t off, crc;
  int len = h ? (int)strlen(h) / 2 : 0;
  uint8_t buf[CHUNK];
  bool ok = hexN(o, 1, 5, off) && h && strlen(h) % 2 == 0 && len >= 1 && len <= CHUNK && hexN(c, 4, 4, crc);
  for (int i = 0; ok && i < len; i++) {
    char two[3] = {h[2 * i], h[2 * i + 1], 0};
    uint32_t b = 0;
    ok = hexN(two, 2, 2, b);
    buf[i] = (uint8_t)b;
  }
  if (!ok) { snprintf(r, n, "err fw data OFFSET HEX(1-%d bytes) CRC16", CHUNK); return Action::NONE; }
  if (st_ != RECEIVING) { snprintf(r, n, "err fw data %lX: no update open (fw begin)", (unsigned long)off); return Action::NONE; }
  if (crc16(buf, len) != crc) { snprintf(r, n, "err fw data %lX: CRC16 wrong, send it again", (unsigned long)off); return Action::NONE; }
  if (prevLen_ && off == prevOff_ && (uint32_t)len == prevLen_ && !memcmp(f_.read(STAGE_START + off), buf, len)) {
    snprintf(r, n, "ok fw data %lX next %lX", (unsigned long)off, (unsigned long)next_);   // repeated chunk
    return Action::NONE;
  }
  uint32_t want = size_ - next_ < (uint32_t)CHUNK ? size_ - next_ : CHUNK;
  if (off != next_ || (uint32_t)len != want) {
    snprintf(r, n, "err fw data %lX: expected offset %lX with %lu bytes", (unsigned long)off, (unsigned long)next_,
             (unsigned long)want);
    return Action::NONE;
  }
  uint32_t w[CHUNK / 4];
  memset(w, 0xFF, sizeof w);
  memcpy(w, buf, len);
  if (!f_.writeWords(STAGE_START + off, w, (len + 3) / 4) || memcmp(f_.read(STAGE_START + off), buf, len)) {
    st_ = IDLE;
    snprintf(r, n, "err fw data %lX: flash write failed, update aborted", (unsigned long)off);
    return Action::NONE;
  }
  prevOff_ = off;
  prevLen_ = len;
  next_ += len;
  snprintf(r, n, "ok fw data %lX next %lX", (unsigned long)off, (unsigned long)next_);
  return Action::NONE;
}

Action Updater::end(char *r, int n) {
  if (st_ != RECEIVING) { snprintf(r, n, "err fw end: no update open (fw begin)"); return Action::NONE; }
  if (next_ != size_) {
    snprintf(r, n, "err fw end: %lu of %lu bytes received", (unsigned long)next_, (unsigned long)size_);
    return Action::NONE;
  }
  if (const char *why = checkImage()) {
    st_ = IDLE;
    snprintf(r, n, "err fw end: %s, update aborted", why);
    return Action::NONE;
  }
  st_ = VERIFIED;
  snprintf(r, n, "ok fw verified version %s size %lu crc %08lX (fw install)", version_, (unsigned long)size_,
           (unsigned long)crc_);
  return Action::NONE;
}

Action Updater::install(char *r, int n) {
  if (st_ != VERIFIED) { snprintf(r, n, "err fw install: no verified image (fw begin, data, end)"); return Action::NONE; }
  const char *why = blocked();
  if (!why) why = checkImage();
  if (why) {
    st_ = IDLE;
    snprintf(r, n, "err fw install: %s, update aborted", why);
    return Action::NONE;
  }
  snprintf(r, n, "ok fw install version %s size %lu: copying, then restarting", version_, (unsigned long)size_);
  return Action::INSTALL;
}

Action Updater::command(char *args, bool checked, uint32_t now, char *r, int n) {
  char *save = nullptr;
  char *sub = strtok_r(args, " \t", &save);
  char *a = sub ? strtok_r(nullptr, " \t", &save) : nullptr;
  char *b = a ? strtok_r(nullptr, " \t", &save) : nullptr;
  char *c = b ? strtok_r(nullptr, " \t", &save) : nullptr;
  char *extra = c ? strtok_r(nullptr, " \t", &save) : nullptr;
  if (!sub || !strcmp(sub, "info")) { info(r, n); return Action::NONE; }
  if (!strcmp(sub, "abort")) {
    snprintf(r, n, "ok fw abort%s", st_ == IDLE ? " (nothing open)" : "");
    st_ = IDLE;
    return Action::NONE;
  }
  if (!checked) { snprintf(r, n, "err fw %s: needs the *XX checksum", sub); return Action::NONE; }
  if (extra) { snprintf(r, n, "err fw %s: too many arguments", sub); return Action::NONE; }
  last_ = now;
  if (!strcmp(sub, "begin")) return begin(a, b, c, r, n);
  if (!strcmp(sub, "data")) return data(a, b, c, r, n);
  if (a) { snprintf(r, n, "err fw %s: no arguments", sub); return Action::NONE; }
  if (!strcmp(sub, "end")) return end(r, n);
  if (!strcmp(sub, "install")) return install(r, n);
  snprintf(r, n, "err fw info | begin SIZE CRC32 VERSION | data OFFSET HEX CRC16 | end | install | abort");
  return Action::NONE;
}

bool Updater::tick(uint32_t now, char *r, int n) {
  if (st_ == IDLE || now - last_ < TIMEOUT_MS) return false;
  st_ = IDLE;
  snprintf(r, n, "err fw: no update command for %lu s, update aborted", (unsigned long)(TIMEOUT_MS / 1000));
  return true;
}

}  // namespace fwupdate
