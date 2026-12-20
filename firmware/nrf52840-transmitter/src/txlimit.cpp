#include "txlimit.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace txlimit {

void powerList(char *buf, int len) {
  static const int steps[] = {8, 7, 6, 5, 4, 3, 2, 0, -4, -8, -12, -16, -20, -40};
  int pos = 0;
  if (len > 0) buf[0] = 0;
  for (int v : steps) {
    if (!validPower(v)) continue;
    int n = snprintf(buf + pos, len - pos, "%s%d", pos ? " " : "", v);
    if (n < 0 || n >= len - pos) break;
    pos += n;
  }
}

uint32_t plannedAirMs(uint32_t aMs, uint32_t bMs, uint32_t holdMs) {
  if (!holdMs) return aMs + bMs + 2 * ROUND_ALLOWANCE_MS;
  int stages = holdMs <= 300 ? 1 : holdMs <= 2500 ? 2 : 3;   // as sendPress (HOLD_STAGE1/2_MS)
  return holdMs + bMs + (stages + 1) * ROUND_ALLOWANCE_MS;
}

// ---- budget --------------------------------------------------------------------------------------
// Bucket e (= now / AIR_BUCKET_MS) lives in slot e % AIR_BUCKETS and counts while it is one of the
// last AIR_BUCKETS buckets. millis() wraps after ~49.7 days; then the old buckets are simply
// forgotten once (the window starts empty).
void AirBudget::reset() {
  memset(ms_, 0, sizeof ms_);
  memset(epoch_, 0, sizeof epoch_);
  any_ = false;
}

void AirBudget::advance(uint32_t now) {
  uint32_t e = now / AIR_BUCKET_MS;
  int slot = e % AIR_BUCKETS;
  if (epoch_[slot] != e || !any_) {
    if (!any_) reset();
    any_ = true;
    epoch_[slot] = e;
    ms_[slot] = 0;
  }
}

uint32_t AirBudget::used(uint32_t now) {
  if (!any_) return 0;
  uint32_t e = now / AIR_BUCKET_MS, sum = 0;
  for (int i = 0; i < AIR_BUCKETS; i++)
    if ((uint32_t)(e - epoch_[i]) < (uint32_t)AIR_BUCKETS) sum += ms_[i];
  return sum;
}

void AirBudget::spend(uint32_t now, uint32_t ms) {
  advance(now);
  ms_[(now / AIR_BUCKET_MS) % AIR_BUCKETS] += ms;
}

bool AirBudget::allow(uint32_t now, uint32_t plannedMs, uint32_t &retryMs) {
  retryMs = 0;
  uint32_t u = used(now);
  if (u + plannedMs <= AIR_BUDGET_MS) return true;
  if (plannedMs > AIR_BUDGET_MS) { retryMs = AIR_WINDOW_MS; return false; }
  uint32_t need = u + plannedMs - AIR_BUDGET_MS, freed = 0;
  uint32_t e = now / AIR_BUCKET_MS, intoBucket = now % AIR_BUCKET_MS;
  // the oldest bucket (age AIR_BUCKETS - 1) leaves the window first
  for (int age = AIR_BUCKETS - 1; age >= 0; age--) {
    uint32_t ep = e - age;
    int slot = ep % AIR_BUCKETS;
    if (epoch_[slot] != ep) continue;
    freed += ms_[slot];
    if (freed >= need) {
      retryMs = (uint32_t)(AIR_BUCKETS - age) * AIR_BUCKET_MS - intoBucket;
      return false;
    }
  }
  retryMs = AIR_WINDOW_MS;                     // not reached (need <= used)
  return false;
}

// ---- checksum ------------------------------------------------------------------------------------
uint8_t checksum(const char *s, int n) {
  uint8_t x = 0;
  for (int i = 0; i < n; i++) x ^= (uint8_t)s[i];
  return x;
}

int stripChecksum(char *line) {
  char *star = strrchr(line, '*');
  if (!star) return 0;
  if (!isxdigit((unsigned char)star[1]) || !isxdigit((unsigned char)star[2]) || star[3]) return -1;
  char hex[3] = {star[1], star[2], 0};
  uint8_t want = (uint8_t)strtol(hex, nullptr, 16);
  if (checksum(line, star - line) != want) return -1;
  *star = 0;
  while (star > line && (star[-1] == ' ' || star[-1] == '\t')) *--star = 0;
  return 1;
}

// ---- numbers -------------------------------------------------------------------------------------
bool parseNum(const char *s, int base, long lo, long hi, long &v) {
  if (!s || !*s) return false;
  int n = strlen(s);
  if (n > 9) return false;
  int i = 0;
  if (base == 10 && s[0] == '-') i = 1;
  if (i == n) return false;
  for (; i < n; i++) {
    unsigned char c = s[i];
    if (base == 16 ? !isxdigit(c) : !isdigit(c)) return false;
  }
  v = strtol(s, nullptr, base);
  return v >= lo && v <= hi;
}

}  // namespace txlimit
