// Receive logic for the nRF24L01+ on the ESP32 (no ESPHome / ESP-IDF here, so it is tested on a PC):
//  - symbol coding of the remote's frames (802.15.4-like, 32 chips per 4-bit symbol, see docs/protocol.md)
//  - "anchors": the nRF24 can only receive a packet after a 5-byte address, so the address is set to
//    40 chips of the frame itself (one symbol + 8 chips of the next); the 32-byte payload then holds
//    the next 8 symbols = 4 MAC bytes
//  - normal reception: one anchor per known remote ID -> MAC bytes 7-9 (counter, group, code)
//  - learning an unknown remote in 3 steps:
//      1. anchor on the constant header (byte 3-4 = 0B 29)  -> bytes 5-7 (ID, counter)
//      2. anchor on that ID                                 -> bytes 7-9 (counter, group, code)
//      3. anchor on that code (byte 9 -> byte 10, A frames) -> bytes 10-13 (b10, checksum, byte 12, CRC low)
//     byte 12 is accepted only when the checksum (byte 11) and the CRC low byte (byte 13) agree.
// Frame nibble positions: N0-7 preamble (0), N8-9 SFD (7, A), N10-11 PHR (F, 0), MAC byte k at
// N(12+2k) (low nibble) and N(13+2k) (high nibble); nibbles go out low nibble first.
#pragma once
#include <cstdint>
#include <cstring>

namespace lumaro_rx {

constexpr uint32_t WORD = 0xC0EF5CD9;

inline uint32_t rotl(uint32_t x, int n) {
  n &= 31;
  return n ? (x << n) | (x >> (32 - n)) : x;
}
// 32 chips of symbol n (on-air order, first chip = MSB)
inline uint32_t sym_chips(int n) {
  uint32_t c = rotl(WORD, 4 * ((8 - (n & 7)) % 8));
  return n >= 8 ? ~c : c;
}
// the last chip of a symbol is inverted when exactly one of it and the next symbol is in this set
inline bool in_flip_set(int n) { return (n >= 2 && n <= 5) || (n >= 10 && n <= 13); }

// 5-byte on-air address = all chips of symbol a (as sent before symbol b) + first 8 chips of b
inline void anchor(int a, int b, uint8_t out[5]) {
  uint32_t ca = sym_chips(a);
  if (in_flip_set(a) != in_flip_set(b)) ca ^= 1;
  uint32_t cb = sym_chips(b);
  out[0] = ca >> 24; out[1] = ca >> 16; out[2] = ca >> 8; out[3] = ca;
  out[4] = cb >> 24;
}

inline int popcount32(uint32_t v) {
  int n = 0;
  while (v) { v &= v - 1; n++; }
  return n;
}

// packet -> 8 nibbles (-1 = too noisy). The address' last byte belongs to the first symbol.
inline void decode(uint8_t last_addr_byte, const uint8_t payload[32], int8_t nib[8], int max_err = 3) {
  uint8_t b[33];
  b[0] = last_addr_byte;
  memcpy(b + 1, payload, 32);
  for (int i = 0; i < 8; i++) {
    uint32_t blk = (uint32_t)b[4 * i] << 24 | (uint32_t)b[4 * i + 1] << 16 | (uint32_t)b[4 * i + 2] << 8 | b[4 * i + 3];
    int best = 99, sym = -1;
    for (int n = 0; n < 16; n++) {
      int e = popcount32(blk ^ sym_chips(n));
      if (e < best) { best = e; sym = n; }
    }
    nib[i] = best <= max_err ? sym : -1;
  }
}

inline uint16_t crc_kermit(const uint8_t *d, int n) {
  uint16_t crc = 0;
  for (int i = 0; i < n; i++) {
    crc ^= d[i];
    for (int k = 0; k < 8; k++) crc = (crc & 1) ? (crc >> 1) ^ 0x8408 : crc >> 1;
  }
  return crc;
}

// checksum constant K of byte 11 for the band of a frequency (see docs/protocol.md)
inline uint8_t band_k(int mhz) {
  if (mhz >= 2472) return 0x9A;
  if (mhz >= 2442) return 0x7C;
  if (mhz >= 2404 && mhz <= 2407) return 0x56;
  return (uint8_t)(0x52 + mhz - 2400);
}

static const uint8_t HEADER[5] = {0x00, 0x27, 0xAB, 0x0B, 0x29};
static const int GROUP_ON[5] = {0, 0x0C, 0x05, 0x06, 0x07};
static const int GROUP_OFF[5] = {0, 0x19, 0x14, 0x15, 0x08};

// group a group button belongs to (0 = not a group button)
inline int group_of_button(int code) {
  code &= 0x3F;
  for (int g = 1; g <= 4; g++)
    if (code == GROUP_ON[g] || code == GROUP_OFF[g]) return g;
  return 0;
}

struct Window {          // one received packet, decoded
  uint8_t pipe;          // 0 / 1
  int8_t nib[8];
  uint32_t ms;
};

struct Press {           // one button press of a known remote (reported once per counter value)
  uint16_t id;
  uint8_t seq, group, code;
  bool ours;             // matches a frame we sent ourselves a moment ago (echo)
};

// end of a held button (code has hold flags in at least one stage): how long it was held, from
// its first frame until release. The remote keeps sending B frames ~0.65 s after release; they
// carry the last stage's counter, so they are subtracted (HOLD_B_TAIL_MS).
struct HoldEnd {
  uint16_t id;
  uint8_t group, code;   // code without hold flags
  uint32_t ms;           // held for (estimate)
  bool ours;             // our own hold (echo)
};

struct Learned {
  uint16_t id;
  uint8_t b12, group, code, seq;
};

inline uint16_t id_of(const uint8_t b[2]) { return (uint16_t)(b[0] << 8 | b[1]); }

class Logic {
 public:
  explicit Logic(int listen_mhz = 2475) : k_(band_k(listen_mhz)) {}
  void set_listen_mhz(int mhz) { k_ = band_k(mhz); }

  // ---- configuration the radio needs (poll config_version(); when it changed, call addresses())
  uint32_t config_version() const { return ver_; }
  int addresses(uint8_t out[2][5]) const {
    for (int p = 0; p < npipes_; p++) memcpy(out[p], addr_[p], 5);
    return npipes_;
  }

  // known remote IDs (normal reception); up to 4 (2 at a time, rotated every 250 ms if more)
  void set_known(const uint16_t *ids, int n) {
    nknown_ = 0;
    for (int i = 0; i < n && nknown_ < 4; i++) {
      bool dup = false;
      for (int j = 0; j < nknown_; j++) dup |= known_[j] == ids[i];
      if (!dup && ids[i]) known_[nknown_++] = ids[i];
    }
    rot_ = 0;
    if (!learning_) program_normal();
  }

  // our own transmission (counters first..last of remote id) -> its echo is marked "ours"
  void note_sent(uint16_t id, uint8_t first, uint8_t last, uint32_t ms) {
    Sent &s = sent_[sent_i_++ % 8];
    s = {id, first, last, ms, true};
  }

  // ---- learning
  void start_learn(uint32_t ms) {
    learning_ = true;
    learn_ok_ = learn_fail_ = false;
    learn_start_ = ms;
    enter_stage(1, ms);
  }
  void stop_learn() {
    learning_ = false;
    program_normal();
  }
  bool learning() const { return learning_; }
  int learn_stage() const { return learning_ ? stage_ : 0; }
  // true once when learning finished successfully / failed (timeout)
  bool learn_result(Learned &out) {
    if (!learn_ok_) return false;
    learn_ok_ = false;
    out = result_;
    return true;
  }
  bool learn_failed() {
    bool f = learn_fail_;
    learn_fail_ = false;
    return f;
  }

  // true once per finished hold (call after tick())
  bool hold_end(HoldEnd &out) {
    if (!hold_ready_) return false;
    hold_ready_ = false;
    out = hold_;
    return true;
  }

  static constexpr uint32_t HOLD_GAP_MS = 250;     // frames of one press come every ~8-50 ms
  static constexpr uint32_t HOLD_END_MS = 300;     // no frame for this long: the press is over
  static constexpr uint32_t HOLD_B_TAIL_MS = 650;  // B frames after release

  // ---- per main-loop call: time-based work (rotation, timeouts)
  void tick(uint32_t ms) {
    // signed: packets are time-stamped by the radio task and may be a few ms newer than `ms`
    if (chain_.active && (int32_t)(ms - chain_.last) > (int32_t) HOLD_END_MS) finish_chain();
    if (learning_) {
      if (ms - learn_start_ > LEARN_TIMEOUT_MS) {
        learning_ = false;
        learn_fail_ = true;
        program_normal();
      } else if (stage_ == 3 && ms - stage_ms_ > STAGE3_TIMEOUT_MS) {
        enter_stage(2, ms);           // e.g. another button was pressed: read its code again
      }
      return;
    }
    if (nknown_ > 2 && ms - rot_ms_ > 250) {
      rot_ms_ = ms;
      rot_ = (rot_ + 2) % nknown_;
      program_normal();
    }
  }

  // ---- one received packet. Returns true and fills `press` when a new press was recognised.
  bool feed(const Window &w, Press &press) {
    if (w.pipe >= npipes_) return false;
    if (learning_) {
      learn_feed(w);
      return false;
    }
    uint16_t id = pipe_id_[w.pipe];
    if (!id) return false;
    // window = b6 low, b6 high, b7 low, b7 high, b8 low, b8 high, b9 low, b9 high
    for (int i = 0; i < 8; i++)
      if (w.nib[i] < 0) return false;
    if (w.nib[0] != (id & 0xF) || w.nib[1] != ((id >> 4) & 0xF)) return false;
    uint8_t seq = w.nib[2] | w.nib[3] << 4, group = w.nib[4] | w.nib[5] << 4, code = w.nib[6] | w.nib[7] << 4;
    if (group > 4 || (code & 0x3F) == 0 || (code & 0x3F) > 0x1F) return false;
    track_hold(id, seq, group, code, w.ms);
    // one press = many frames (A and B type, ~90 per frequency): report it once, after 2 equal frames
    for (Seen &s : seen_)
      if (s.id == id && s.seq == seq && w.ms - s.ms < 3000) {
        s.ms = w.ms;
        if (s.group != group || s.code != code) return false;   // inconsistent: wait for more
        if (s.count >= 2 || ++s.count != 2) return false;            // (saturates: long holds)
        press = {id, seq, group, code, is_ours(id, seq, w.ms)};
        return true;
      }
    Seen &n = seen_[seen_i_++ % 8];
    n = {id, seq, group, code, 1, w.ms};
    return false;
  }

  static constexpr uint32_t LEARN_TIMEOUT_MS = 60000;
  static constexpr uint32_t STAGE3_TIMEOUT_MS = 8000;

 private:
  struct Seen { uint16_t id; uint8_t seq, group, code, count; uint32_t ms; };
  struct Chain { bool active; uint16_t id; uint8_t base, group, first_seq, seq, flags; uint32_t start, last; };
  struct Cand { bool used; uint16_t id; uint8_t seq, group, code; uint32_t ms; };

  // one press of a button, across its hold stages (a new counter per stage, same base code).
  // A frame that does not continue the current press starts a new one only when a second
  // equal frame follows (a single misread frame must not cut a hold in two).
  void track_hold(uint16_t id, uint8_t seq, uint8_t group, uint8_t code, uint32_t ms) {
    Chain &c = chain_;
    uint8_t base = code & 0x3F, flags = code & 0xC0;
    bool cont = c.active && c.id == id && c.base == base && (int32_t)(ms - c.last) <= (int32_t) HOLD_GAP_MS &&
                (seq == c.seq || (flags && (uint8_t)(seq - c.seq) <= 2));
    if (cont) {
      c.last = ms;
      c.seq = seq;
      c.flags |= flags;
      cand_.used = false;
      return;
    }
    if (c.active && !(cand_.used && cand_.id == id && cand_.seq == seq && cand_.code == code &&
                      (int32_t)(ms - cand_.ms) <= (int32_t) HOLD_GAP_MS)) {
      cand_ = {true, id, seq, group, code, ms};      // wait for a second frame
      return;
    }
    uint32_t start = (c.active && cand_.used) ? cand_.ms : ms;
    if (c.active) finish_chain();
    c = {true, id, base, group, seq, seq, flags, start, ms};
    cand_.used = false;
  }
  void finish_chain() {
    Chain &c = chain_;
    c.active = false;
    if (!c.flags) return;                       // a tap
    uint32_t d = c.last - c.start;
    d = d > HOLD_B_TAIL_MS + 300 ? d - HOLD_B_TAIL_MS : 300;
    hold_ = {c.id, c.group, c.base, d, is_ours(c.id, c.first_seq, c.last)};
    hold_ready_ = true;
  }
  struct Sent { uint16_t id; uint8_t first, last; uint32_t ms; bool used; };

  bool is_ours(uint16_t id, uint8_t seq, uint32_t ms) const {
    for (const Sent &s : sent_)
      if (s.used && s.id == id && ms - s.ms < 5000 && (uint8_t)(seq - s.first) <= (uint8_t)(s.last - s.first))
        return true;
    return false;
  }

  void set_pipes(int n) {
    npipes_ = n;
    ver_++;
  }
  // anchor for remote id: high nibble of byte 5 + low nibble of byte 6 -> window from byte 6.
  // 12 of the 16 ID bits are checked (anchor + window); very repetitive IDs (e.g. 1111) could also
  // match inside another remote's frame - the real remotes' IDs (2EA5, 5F29) do not.
  static void id_anchor(uint16_t id, uint8_t out[5]) { anchor((id >> 12) & 0xF, id & 0xF, out); }

  void program_normal() {
    int n = nknown_ < 2 ? nknown_ : 2;
    for (int p = 0; p < n; p++) {
      pipe_id_[p] = known_[(rot_ + p) % nknown_];
      id_anchor(pipe_id_[p], addr_[p]);
    }
    if (n == 2 && pipe_id_[0] == pipe_id_[1]) n = 1;
    set_pipes(n);
  }

  void enter_stage(int st, uint32_t ms) {
    stage_ = st;
    stage_ms_ = ms;
    for (Vote &v : votes_) v = {0, 0};
    pipe_id_[0] = pipe_id_[1] = 0;
    if (st == 1) anchor(0x0, 0x9, addr_[0]);                         // byte 3 high (0) + byte 4 low (9)
    else if (st == 2) id_anchor(result_.id, addr_[0]);
    else anchor(stage_b9_ >> 4, result_.code & 0xF, addr_[0]);        // byte 9 high + byte 10 low (A frames)
    set_pipes(1);
  }

  // votes for learning candidates (a pattern can also match elsewhere in the frame, e.g. an ID
  // that contains 0B 29): the first value with `need` votes wins
  struct Vote { uint32_t key; int n; };
  Vote votes_[6] = {};
  int vote(uint32_t key) {
    for (Vote &v : votes_)
      if (v.n && v.key == key) return ++v.n;
    Vote *low = &votes_[0];
    for (Vote &v : votes_)
      if (v.n < low->n) low = &v;
    *low = {key, 1};
    return 1;
  }

  static bool full(const Window &w) {
    for (int i = 0; i < 8; i++)
      if (w.nib[i] < 0) return false;
    return true;
  }
  static uint8_t byte_at(const Window &w, int i) { return w.nib[2 * i] | w.nib[2 * i + 1] << 4; }

  void learn_feed(const Window &w) {
    if (w.pipe != 0 || !full(w)) return;
    if (stage_ == 1) {
      // window = 9, 2 (byte 4 = 29), byte 5, byte 6, byte 7
      if (w.nib[0] != 9 || w.nib[1] != 2) return;
      uint16_t id = byte_at(w, 1) << 8 | byte_at(w, 2);
      if (vote(id) >= 3) {
        result_.id = id;
        enter_stage(2, w.ms);
      }
    } else if (stage_ == 2) {
      // window = b6 low, b6 high, b7, b8, b9
      if (w.nib[0] != (result_.id & 0xF) || w.nib[1] != ((result_.id >> 4) & 0xF)) return;
      uint8_t group = byte_at(w, 2), b9 = byte_at(w, 3);
      if (group > 4 || (b9 & 0x3F) == 0 || (b9 & 0x3F) > 0x1F) return;
      if (vote(group << 8 | b9) >= 2) {
        int g = group_of_button(b9);
        result_.group = g ? g : group;
        result_.code = b9 & 0x3F;
        result_.seq = byte_at(w, 1);
        stage_b9_ = b9;
        stage_group_byte_ = group;
        enter_stage(3, w.ms);
      }
    } else {
      // window = b10, b11, b12, b13 (A frames: b10 = code)
      if (byte_at(w, 0) != result_.code) return;
      uint8_t b11 = byte_at(w, 1), b12 = byte_at(w, 2), b13 = byte_at(w, 3);
      uint8_t mac[13];
      memcpy(mac, HEADER, 5);
      mac[5] = result_.id >> 8;
      mac[6] = result_.id & 0xFF;
      mac[8] = stage_group_byte_;
      mac[9] = stage_b9_;
      mac[10] = result_.code;
      uint8_t sum = k_;
      for (int i = 0; i <= 10; i++)
        if (i != 7) sum += mac[i];
      mac[7] = (uint8_t)(b11 - sum);                                  // counter from the checksum
      mac[11] = b11;
      mac[12] = b12;
      if ((crc_kermit(mac, 13) & 0xFF) != b13) return;                // byte 12 (or the rest) wrong
      if (vote(b12) >= 2) {
        result_.b12 = b12;
        result_.seq = mac[7];
        if (!result_.group) {                                         // no group known: start over
          enter_stage(2, w.ms);
          return;
        }
        learning_ = false;
        learn_ok_ = true;
        program_normal();
      }
    }
  }

  uint8_t k_;
  uint32_t ver_ = 1;
  int npipes_ = 0;
  uint8_t addr_[2][5] = {};
  uint16_t pipe_id_[2] = {0, 0};
  uint16_t known_[4] = {};
  int nknown_ = 0, rot_ = 0;
  uint32_t rot_ms_ = 0;
  Seen seen_[8] = {};
  Chain chain_ = {};
  Cand cand_ = {};
  HoldEnd hold_ = {};
  bool hold_ready_ = false;
  unsigned seen_i_ = 0;
  Sent sent_[8] = {};
  unsigned sent_i_ = 0;
  // learning
  bool learning_ = false, learn_ok_ = false, learn_fail_ = false;
  int stage_ = 0;
  uint32_t learn_start_ = 0, stage_ms_ = 0;
  uint8_t stage_b9_ = 0, stage_group_byte_ = 0;
  Learned result_ = {};
};

}  // namespace lumaro_rx
