#include "txplan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lumaro_frame.h"
#include "txlimit.h"

namespace txplan {

int defaultChans(Chan *out) {
  static const uint16_t f[6] = {2404, 2407, 2442, 2445, 2472, 2475};
  for (int i = 0; i < 6; i++) out[i] = {f[i], lumaro::defaultK(f[i]), true};
  return 6;
}

static bool parseUInt(const char *s, const char *end, int base, long lo, long hi, long &v) {
  if (s == end) return false;
  char tmp[12];
  int n = end - s;
  if (n >= (int)sizeof tmp) return false;
  memcpy(tmp, s, n);
  tmp[n] = 0;
  return txlimit::parseNum(tmp, base, lo, hi, v);    // digits of the base only
}

bool parseChan(const char *tok, Chan &c) {
  if (!tok) return false;
  const char *colon = strchr(tok, ':');
  const char *end = colon ? colon : tok + strlen(tok);
  long mhz, k;
  if (!parseUInt(tok, end, 10, TX_MHZ_MIN, TX_MHZ_MAX, mhz)) return false;   // transmit range
  if (colon) {
    if (!parseUInt(colon + 1, colon + 1 + strlen(colon + 1), 16, 0, 0xFF, k)) return false;
  } else {
    k = lumaro::defaultK(mhz);
  }
  c = {(uint16_t)mhz, (uint8_t)k, true};
  return true;
}

void formatChan(const Chan &c, char *buf, int len) { snprintf(buf, len, "%u:%02X", c.mhz, c.k); }

void makePlan(const Chan *c, int n, Plan &p) {
  p.nBands = 0;
  p.nSlots = 0;
  for (int i = 0; i < n && i < MAX_CHANS; i++) {
    if (!c[i].use) continue;
    int b = 0;
    while (b < p.nBands && p.bandK[b] != c[i].k) b++;
    if (b == p.nBands) p.bandK[p.nBands++] = c[i].k;
    p.mhz[p.nSlots] = c[i].mhz;
    p.band[p.nSlots] = b;
    p.nSlots++;
  }
}

int addFreqSpec(const char *tok, uint16_t *out, int n, int max) {
  if (!tok) return -1;
  const char *dash = strchr(tok, '-');
  long a, b;
  if (dash) {
    if (!parseUInt(tok, dash, 10, MHZ_MIN, MHZ_MAX, a) ||
        !parseUInt(dash + 1, dash + 1 + strlen(dash + 1), 10, MHZ_MIN, MHZ_MAX, b) || b < a)
      return -1;
  } else {
    if (!parseUInt(tok, tok + strlen(tok), 10, MHZ_MIN, MHZ_MAX, a)) return -1;
    b = a;
  }
  for (long f = a; f <= b; f++) {
    bool dup = false;
    for (int i = 0; i < n; i++) dup |= out[i] == f;
    if (dup) continue;
    if (n >= max) return -1;
    out[n++] = (uint16_t)f;
  }
  return n;
}

}  // namespace txplan
