// Firmware update over the serial line (the ESP32's UART, or USB serial): no hardware dependencies,
// tested on a PC (test/fwupdate_test.cpp). The flash itself is behind the Flash interface
// (board.cpp: NVMC; tests: a simulated flash).
//
// The UF2 bootloader cannot take an update over the UART pins and has no "install on next start",
// so the application updates itself (docs/research-log.md, 2026-12-20):
//   1. "fw begin" erases a staging area above the running application (STAGE_START),
//   2. "fw data" chunks are written there, one at a time, each answered before the next
//      (stop and wait: the UART buffer is small, and the CPU stalls while the flash erases),
//   3. "fw end" checks the whole image (size, CRC-32, vector table, image descriptor),
//   4. "fw install" copies it over the application from RAM, with interrupts off (copyImage below):
//      the vector-table page is erased first and written last, so an interruption leaves an
//      empty vector table and the bootloader stays in its USB (UF2) mode instead of starting a
//      half-written application. Then the chip restarts into the new firmware.
// The bootloader accepts the new application because its settings say "valid application, no CRC"
// (that is what UF2 flashing leaves); "fw install" refuses if they say anything else.
//
// Commands (after "fw"; numbers hex unless noted; every line except info / abort needs the *XX
// line checksum):
//   fw info                       state, limits, bootloader settings
//   fw begin SIZE CRC32 VERSION   SIZE decimal, CRC32 as zlib.crc32 (8 hex digits), VERSION as in
//                                 the image's descriptor (e.g. 2.1.0). Erases the staging area
//                                 (about 0.1 s per 4 KB page) before it answers.
//   fw data OFFSET HEX CRC16      CHUNK bytes at OFFSET (the last chunk: the rest), CRC16 =
//                                 CRC-16/CCITT-FALSE of the bytes. Answer "ok fw data OFFSET next N".
//                                 The same chunk again (lost answer) is answered again.
//   fw end                        checks the image -> "ok fw verified ..."
//   fw install                    copies and restarts (answers first)
//   fw abort                      forget the update
// While an update is open (begin .. install / abort), sending is refused; after TIMEOUT_MS without
// an fw command it is aborted.
#pragma once
#include <stdint.h>

namespace fwupdate {

constexpr int UPDATE_PROTO = 1;                  // version of these commands ("ver": fwupdate 1)
constexpr uint32_t PAGE = 4096;
constexpr uint32_t APP_START = 0x26000;          // after the SoftDevice S140 6.x
constexpr uint32_t STAGE_START = 0x80000;        // staging area for the new image
constexpr uint32_t MAX_IMAGE = STAGE_START - APP_START;   // 360 KB, the staging area is as large
constexpr uint32_t STAGE_END = STAGE_START + MAX_IMAGE;   // 0xDA000, below the Arduino file system
constexpr uint32_t BL_SETTINGS = 0xFF000;        // bootloader settings page
constexpr uint32_t UICR_BOOTLOADER = 0x10001014; // bootloader start address in UICR
constexpr uint32_t BOOTLOADER_START = 0xF4000;
constexpr uint32_t MIN_IMAGE = 1024;
constexpr int CHUNK = 64;                        // bytes per "fw data" line (128 hex digits)
constexpr uint32_t TIMEOUT_MS = 30000;
constexpr uint32_t RAM_START = 0x20000000, RAM_END = 0x20040000;
static_assert(STAGE_END <= 0xED000, "staging area must stay below the Arduino file system");

// Descriptor in every image that can be updated this way; "fw end" looks for it in the new image.
struct ImageInfo {
  uint32_t magic0;                               // MAGIC0
  uint32_t magic1;                               // MAGIC1
  char board[24];
  char version[16];
  int32_t powerCapDbm;                           // the image's TX_POWER_CAP_DBM
  uint32_t uartProto;                            // the image's txlimit::PROTO_VERSION
  uint32_t updateProto;                          // UPDATE_PROTO of the image
  uint32_t magic2;                               // ~MAGIC0
};
constexpr uint32_t MAGIC0 = 0x58544D4C;          // "LMTX"
constexpr uint32_t MAGIC1 = 0x31474D49;          // "IMG1"
#define LUMARO_TX_BOARD "promicro-nrf52840"
extern const ImageInfo IMAGE_INFO;               // this build's descriptor

// first descriptor in img[0..size) at a 4-byte boundary, nullptr if none
const ImageInfo *findInfo(const uint8_t *img, uint32_t size);
uint32_t crc32(const uint8_t *d, uint32_t n, uint32_t crc = 0);   // as zlib.crc32
uint16_t crc16(const uint8_t *d, uint32_t n);                     // CRC-16/CCITT-FALSE

// flash access (board.cpp on the chip, a simulation in the tests)
struct Flash {
  virtual const uint8_t *read(uint32_t addr) = 0;          // memory-mapped
  virtual bool erasePage(uint32_t addr) = 0;               // feeds the watchdog
  virtual bool writeWords(uint32_t addr, const uint32_t *w, int n) = 0;
  virtual uint32_t appEnd() = 0;                           // end of the running image in flash
  virtual bool softdeviceEnabled() = 0;
  virtual ~Flash() {}
};

enum class Action { NONE, INSTALL };

class Updater {
 public:
  explicit Updater(Flash &f) : f_(f) {}
  // args = the line after "fw" (lower case); reply = the answer line (without newline)
  Action command(char *args, bool checked, uint32_t now, char *reply, int n);
  // true if an open update timed out (reply = the message)
  bool tick(uint32_t now, char *reply, int n);
  bool active() const { return st_ != IDLE; }
  uint32_t size() const { return size_; }
  // why installing is impossible on this board (nullptr: possible)
  const char *blocked();

 private:
  enum State { IDLE, RECEIVING, VERIFIED };
  Action begin(char *s, char *c, char *v, char *reply, int n);
  Action data(char *o, char *h, char *c, char *reply, int n);
  Action end(char *reply, int n);
  Action install(char *reply, int n);
  void info(char *reply, int n);
  const char *checkImage();
  Flash &f_;
  State st_ = IDLE;
  uint32_t size_ = 0, crc_ = 0, next_ = 0, prevOff_ = 0, prevLen_ = 0, last_ = 0;
  char version_[16] = "";
};

// The copy, generic over the flash operations so that the PC test runs the same code (with power
// cuts at every step). On the chip it is instantiated in a function that runs from RAM with
// interrupts off (board.cpp), so everything here must be inlined: no calls, no library functions.
//   Ops: erase(addr), write(addr, word), read(addr) -> word, feed()
// Order: erase the vector-table page; erase and write every other page; write the vector-table
// page except its first two words; then the reset vector, then the initial stack pointer. Until
// the last two writes, the first two words are empty and the bootloader does not start the
// application (bootloader_app_is_valid: "invalid if the first 2 words are all 0xFFFFFFFF").
template <class Ops>
__attribute__((always_inline)) inline void copyImage(Ops &o, uint32_t dst, uint32_t src, uint32_t size) {
  const uint32_t pages = (size + PAGE - 1) / PAGE;
  o.feed();
  o.erase(dst);
  o.feed();
  for (uint32_t p = 1; p < pages; p++) {
    o.erase(dst + p * PAGE);
    uint32_t bytes = size - p * PAGE;
    if (bytes > PAGE) bytes = PAGE;
    const uint32_t words = (bytes + 3) / 4;
    for (uint32_t i = 0; i < words; i++) o.write(dst + p * PAGE + 4 * i, o.read(src + p * PAGE + 4 * i));
    o.feed();
  }
  const uint32_t words0 = ((size < PAGE ? size : PAGE) + 3) / 4;
  for (uint32_t i = 2; i < words0; i++) o.write(dst + 4 * i, o.read(src + 4 * i));
  o.write(dst + 4, o.read(src + 4));
  o.write(dst, o.read(src));
  o.feed();
}

}  // namespace fwupdate
