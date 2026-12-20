// PC stand-in for the Arduino core, just enough for src/main.cpp (test/cmd_test.cpp, fuzzing).
// (printf has no format attribute: uint32_t is "unsigned long" on the nRF52840, so its %lu are right
// there but not on a PC.)
#pragma once
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>

struct GPIO_T { uint32_t OUTSET, OUTCLR, DIRSET; };
extern GPIO_T g_p0;
#define NRF_P0 (&g_p0)

extern uint32_t g_ms;                        // test clock; every millis() call also moves it by 1 ms
inline uint32_t millis() { return g_ms += 1; }
inline uint32_t micros() { return g_ms * 1000; }
inline void delay(int) {}
inline void yield() {}

struct Print {
  virtual size_t write(uint8_t c) = 0;
  virtual size_t write(const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) write(b[i]);
    return n;
  }
  size_t print(const char *s) { return write((const uint8_t *)s, strlen(s)); }
  size_t println(const char *s = "") { print(s); return print("\n"); }
  size_t printf(const char *f, ...) {
    char b[600];
    va_list a;
    va_start(a, f);
    int n = vsnprintf(b, sizeof b, f, a);
    va_end(a);
    return write((const uint8_t *)b, n < 0 ? 0 : (n > 599 ? 599 : n));
  }
  virtual ~Print() {}
};
struct Stream : Print {
  virtual int available() = 0;
  virtual int read() = 0;
};
// input from `in`, output appended to `out`; `room` = what availableForWrite() reports
struct SerialT : Stream {
  const uint8_t *in = nullptr;
  size_t n = 0, pos = 0;
  std::string out;
  int room = 1 << 20;
  bool open = true;
  using Print::write;
  size_t write(uint8_t c) override { out += (char)c; return 1; }
  size_t write(const uint8_t *b, size_t k) override { out.append((const char *)b, k); return k; }
  int available() override { return pos < n; }
  int read() override { return in[pos++]; }
  int availableForWrite() { return room; }
  void begin(int) {}
  void setPins(int, int) {}
  void flush() {}
  explicit operator bool() { return open; }
};
extern SerialT Serial, Serial1;
