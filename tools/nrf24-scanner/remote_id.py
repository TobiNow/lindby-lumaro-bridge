#!/usr/bin/env python3
"""Recognise the Lindby remote's buttons by decoding their frames (receive only, scanner firmware).

Frame (IEEE 802.15.4-like, ~1 Mchip/s, see documentation.md), MAC bytes:
  0-4  00 27 AB 0B 29         constant (same for both remotes)
  5-6  remote ID: 2E A5 (remote 1), 5F 29 (remote 2)
  7    sequence counter
  8    group the remote has currently selected (set by the last G ON/OFF tap, 00 = none yet)
  9    flags | code   (0xC0 set while the button is held)
  10   code (or 00)
  11   (sum of bytes 0-10 + K) & 0xFF, K per band: 0x56 (2404/2407), 0x7C (2442/2445), 0x9A (2472/2475)
  12   F8 (remote 1) / F4 (remote 2): per remote
  13-14 CRC-16 (802.15.4 / KERMIT)
The scanner anchors inside each remote's ID (pipe 0: remote 1, pipe 1: remote 2), so every window
shows bytes 7-9 and which remote sent it.
A button is identified by its code (b9 & 0x3F, 0x01-0x1F, unique). Byte 8 tells which group the
command is for. (Holding a group button does not select the group: the held walk frames had 00.)

Usage (with the PlatformIO Python, which has pyserial):
  PY=~/.local/share/uv/tools/platformio/bin/python
  $PY remote_id.py test             # press any button, the script tells you which one
  $PY remote_id.py learn --labels "G3 ON,G3 OFF"   # re-learn buttons (all 31 are built in)
  $PY remote_id.py quiz --rounds 20 # the script asks for a random button and checks your press
  $PY remote_id.py list             # show the code table

Code table: codes.json (the built-in table below is used as a start). Raw lines: logs/remote_id-<time>.log
"""
import argparse
import collections
import datetime
import json
import os
import queue
import random
import re
import sys
import threading
import time

import serial

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_PORT = "/dev/ttyACM0"   # or the stable name: ls /dev/serial/by-id/ (pass it with --port)
ADDR0, ADDR1 = "C0EF5CD9C0", "3F10A3263F"      # "0 0" anchors (used by other scripts)
STATUS_RE = re.compile(r"# mode (\w+)\s+ch (\d+) .*rate (\w+)\s+addr (\w+)(?: p1 (\w+))?")
PKT_RE = re.compile(r"P +\d+ ch\d+ \S+ (\w+) ([0-9A-F]{64})")

# code (b9 & 0x3F) -> name. All 31 buttons use the codes 0x01-0x1F exactly once (2026-12-18).
# Byte 8 is NOT part of the button: it is the group the remote currently has selected (0 = none yet),
# i.e. the group the command is meant for.
BUILTIN = {
    "01": "ON", "09": "OFF", "10": "10%", "16": "20%", "1A": "50%", "1D": "75%",
    "1F": "CDL", "02": "DL", "17": "CW", "1B": "WW", "1E": "M ON", "0A": "M OFF",
    "11": "+", "18": "-", "03": "cold", "0B": "night", "12": "warm", "1C": "ED", "04": "lock",
    "13": "timer 10 min", "0D": "timer 20 min", "0E": "timer 30 min", "0F": "timer 60 min",
    "0C": "G1 ON", "19": "G1 OFF", "05": "G2 ON", "14": "G2 OFF",
    "06": "G3 ON", "15": "G3 OFF", "07": "G4 ON", "08": "G4 OFF",
}
GROUP_BUTTONS = ["G1 ON", "G1 OFF", "G2 ON", "G2 OFF", "G3 ON", "G3 OFF", "G4 ON", "G4 OFF"]

# ---------------------------------------------------------------- symbol decoding
WORD = 0xC0EF5CD9
M32 = 0xFFFFFFFF


def _rotl(x, n):
    return ((x << n) | (x >> (32 - n))) & M32


CANDIDATES = []                       # (32-bit chips, nibble char)
for _k in range(8):
    _r = _rotl(WORD, 4 * _k)
    CANDIDATES.append((_r, "%X" % ((8 - _k) % 8)))            # Rk
    CANDIDATES.append((_r ^ M32, "%X" % (8 + (8 - _k) % 8)))  # Ik


def chips(nibble):
    """32-bit chip word (8 hex chars, on-air order) of a symbol nibble 0-F"""
    n = int(nibble, 16)
    k = (8 - (n & 7)) % 8
    c = _rotl(WORD, 4 * k)
    return "%08X" % (c ^ M32 if n >= 8 else c)


# On air, the LAST chip of a symbol is inverted when exactly one of it and the next symbol is in
# FLIPSET (measured 2026-12-18 over 212 symbol pairs, 100 % deterministic).
FLIPSET = set("2345ABCD")


def flip_last(a, b):
    return (a in FLIPSET) != (b in FLIPSET)


def onair_hex(nibbles):
    """exact on-air bit stream (hex) of a symbol string, for anchors and for transmitting.
    The last symbol's final chip depends on the symbol after it; it is left as in the table."""
    out = []
    for i, a in enumerate(nibbles):
        c = int(chips(a), 16)
        if i + 1 < len(nibbles) and flip_last(a, nibbles[i + 1]):
            c ^= 1
        out.append("%08X" % c)
    return "".join(out)


def decode(addr, payload_hex, max_err=3):
    """Packet -> string of 8 nibbles ('?' = block too noisy). The address' last byte belongs to
    the first symbol, so it is put back in front of the payload."""
    pre = int(addr[-2:], 16)                       # last on-air address byte
    bits = (pre << 256) | int(payload_hex, 16)     # 264 bits = 8 full symbols + 8 spare chips
    out = []
    for i in range(8):
        block = (bits >> (264 - 32 * (i + 1))) & M32
        err, ch = min((bin(block ^ c).count("1"), ch) for c, ch in CANDIDATES)
        out.append(ch if err <= max_err else "?")
    return "".join(out)


# ---------------------------------------------------------------- serial / scanner
class Scanner:
    def __init__(self, port, log):
        self.state = {}
        self.status = threading.Event()
        self.packets = queue.Queue()
        self.tag = "setup"
        self.log = log
        self.stop = False
        self.ser = serial.Serial()
        self.ser.port, self.ser.baudrate, self.ser.timeout = port, 921600, 0.05
        self.ser.dtr = False
        self.ser.rts = False
        self.ser.open()
        self.ser.rts = True            # reset the board into a known state
        time.sleep(0.1)
        self.ser.rts = False
        self.thread = threading.Thread(target=self._reader, daemon=True)
        self.thread.start()
        time.sleep(2.5)                # boot

    def _reader(self):
        buf = b""
        while not self.stop:
            buf += self.ser.read(4096)
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", errors="replace").rstrip("\r")
                now = time.time()
                stamp = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
                self.log.write(f"{stamp} [{self.tag}] {line}\n")
                m = STATUS_RE.search(line)
                if m:
                    self.state = dict(mode=m.group(1), ch=int(m.group(2)), rate=m.group(3),
                                      addr=m.group(4), addr2=m.group(5) or "")
                    self.status.set()
                    continue
                m = PKT_RE.search(line)
                if m:
                    self.packets.put((now, m.group(1), m.group(2)))

    def send(self, keys, timeout=2.0):
        self.status.clear()
        self.ser.write(keys.encode())
        if not self.status.wait(timeout):
            raise RuntimeError(f"scanner did not answer to {keys!r} - is the scanner firmware flashed?")

    def setup(self, ch, rate="1M", a0=ADDR0, a1=ADDR1):
        self.send("?")
        self.send(f"@{a0};")
        self.send(f"&{a1};")
        if self.state.get("mode") != "CAPTURE":
            self.send("p")
        self.send(f"{ch}c")
        for _ in range(3):
            if self.state.get("rate") == rate:
                break
            self.send("r")
        s = self.state
        if (s.get("mode"), s.get("ch"), s.get("rate"), s.get("addr"), s.get("addr2")) != \
                ("CAPTURE", ch, rate, a0, a1):
            raise RuntimeError(f"could not set up the scanner, it reports {s}")

    def flush(self):
        while not self.packets.empty():
            self.packets.get_nowait()

    def burst(self, start_timeout, end_silence):
        """Wait for packets, then collect until end_silence seconds without packets.
        Returns a list of decoded symbol strings (None on start timeout)."""
        out = []
        try:
            _, a, p = self.packets.get(timeout=start_timeout)
        except queue.Empty:
            return None
        out.append(decode(a, p))
        while True:
            try:
                _, a, p = self.packets.get(timeout=end_silence)
            except queue.Empty:
                return out
            out.append(decode(a, p))

    def close(self):
        self.stop = True
        self.thread.join(1)
        self.ser.close()




# ---------------------------------------------------------------- frame fields
def anchor(a, b):
    """5-byte address = all chips of symbol a (as on air before b) + first 8 chips of symbol b"""
    return onair_hex(a + b)[:10]


# Remote ID = MAC bytes 5-6 (hex, as bytes). Max. 2 remotes (nRF24 pipes 0 and 1).
REMOTES = {"remote 1": "2EA5", "remote 2": "5F29"}


def _remote_anchor(idhex):
    """anchor on the ID's middle nibbles; the window then starts with the last 2 ID nibbles"""
    nib = idhex[1] + idhex[0] + idhex[3] + idhex[2]          # low nibble first on air
    return anchor(nib[1], nib[2]), nib[2:]


ANCHORS = {}
for _name, _id in REMOTES.items():
    _a, _prefix = _remote_anchor(_id)
    ANCHORS[_a] = (_name, _prefix)
ANCH0, ANCH1 = list(ANCHORS)[:2]


def parse_r(addr, payload_hex):
    """window -> (remote, seq, group, b9) or None.  Nibbles are low nibble first."""
    if addr not in ANCHORS:
        return None
    name, prefix = ANCHORS[addr]
    w = decode(addr, payload_hex)
    if w[:2] != prefix or "?" in w[2:8]:
        return None
    f = w[2:8]
    return name, int(f[1] + f[0], 16), int(f[3] + f[2], 16), int(f[5] + f[4], 16)


def parse(addr, payload_hex):
    """window -> (seq, group, b9) or None"""
    f = parse_r(addr, payload_hex)
    return f[1:] if f else None


def key_of(grp, b9):
    return f"{b9 & 0x3F:02X}"


class Press:
    """all frames of one button press"""

    def __init__(self, frames):
        self.frames = frames
        self.keys = collections.Counter(key_of(g, b) for _, g, b in frames)
        self.key, self.votes = self.keys.most_common(1)[0]
        self.grp = collections.Counter(g for _, g, b in frames if key_of(g, b) == self.key).most_common(1)[0][0]
        self.held = any(b & 0xC0 for _, g, b in frames if key_of(g, b) == self.key)
        self.seqs = sorted({s for s, g, b in frames if key_of(g, b) == self.key})

    def describe(self, table):
        name = table.get(self.key, "UNKNOWN")
        seq = "/".join(f"{s:02X}" for s in self.seqs[:4])
        sure = "" if self.votes >= 3 and self.votes >= 0.8 * len(self.frames) else "  (unsure)"
        return (f"{name:13} [{self.key}] grp {self.grp}  {'held' if self.held else 'tap '}  seq {seq:12}"
                f" {self.votes}/{len(self.frames)} frames{sure}")


def burst(sc, start_timeout, end_silence=0.6):
    """frames of the next press (None on timeout)"""
    frames = []
    end = None
    deadline = time.time() + start_timeout
    while True:
        wait = (deadline - time.time()) if end is None else end_silence
        if wait <= 0:
            return None
        try:
            _, addr, payload = sc.packets.get(timeout=wait)
        except queue.Empty:
            return Press(frames) if frames else None
        f = parse(addr, payload)
        if f:
            frames.append(f)
            end = True


# ---------------------------------------------------------------- code table
def load_table(path):
    table = dict(BUILTIN)
    if os.path.exists(path):
        with open(path) as f:
            for k, v in json.load(f).items():
                table[k.split(":")[-1]] = v      # old files used "group:code" keys
    return table


def save_learned(path, learned):
    old = json.load(open(path)) if os.path.exists(path) else {}
    old.update(learned)
    with open(path + ".tmp", "w") as f:
        json.dump(old, f, indent=1, sort_keys=True)
    os.replace(path + ".tmp", path)


# ---------------------------------------------------------------- modes
def do_learn(sc, args):
    table = load_table(args.db)
    labels = [l.strip() for l in args.labels.split(",")] if args.labels else \
        [l for l in GROUP_BUTTONS if l not in table.values()]
    if not labels:
        print("All group buttons are known already. Use --labels to re-learn specific buttons.")
        return
    print("For each button: press Enter, then TAP the button once.  s = skip, q = finish.\n")
    for label in labels:
        while True:
            ans = input(f"Next: [{label}]  Enter / s / q: ").strip().lower()
            if ans == "q":
                return
            if ans == "s":
                break
            sc.flush()
            sc.tag = f"learn {label}"
            print(f"    >>> tap [{label}] now <<<", flush=True)
            p = burst(sc, start_timeout=15)
            sc.tag = "idle"
            if p is None or p.votes < 3:
                print("    no clear frames - try again")
                continue
            other = table.get(p.key)
            print(f"    {p.describe(table)}")
            if other and other != label:
                print(f"    !!! code [{p.key}] is already '{other}' - pressed the right button? (s to skip)")
                continue
            for k in [k for k, v in table.items() if v == label and k != p.key]:
                del table[k]
            table[p.key] = label
            save_learned(args.db, {p.key: label})
            break


def events(sc, confirm=2):
    """Yield one event per press as soon as it is seen: a press = a new (seq, code, group).
    'confirm' identical frames are needed, so a single corrupted frame does not count.
    Held buttons send new seq values while held, so they show up as repeats."""
    counts = collections.Counter()
    done = collections.deque(maxlen=32)          # recently reported presses (trailing frames)
    while True:
        try:
            _, addr, payload = sc.packets.get(timeout=1.0)
        except queue.Empty:
            continue
        f = parse_r(addr, payload)
        if not f:
            continue
        remote, seq, grp, b9 = f
        k = (remote, seq, grp, b9 & 0x3F)
        if k in done:
            continue
        counts[k] += 1
        if counts[k] >= confirm:
            done.append(k)
            del counts[k]
            if len(counts) > 200:
                counts.clear()
            yield remote, seq, grp, b9


def do_test(sc, args):
    table = load_table(args.db)
    print("Press buttons (also quickly in a row). Ctrl+C ends.\n")
    sc.flush()
    sc.tag = "test"
    last = {}
    for n, (remote, seq, grp, b9) in enumerate(events(sc), 1):
        code = f"{b9 & 0x3F:02X}"
        name = table.get(code, "UNKNOWN")
        held = "held" if b9 & 0xC0 else "tap "
        gap = f"+{(seq - last[remote]) & 0xFF}" if remote in last else ""
        last[remote] = seq
        ctx = f"for group {grp}" if grp else "no group selected yet"
        line = f"#{n:3}  {remote}  {name:13} [{code}]  {held}  seq {seq:02X} {gap:4}  -> {ctx}"
        sc.log.write(f"# {line}\n")
        print(line, flush=True)


def do_quiz(sc, args):
    table = load_table(args.db)
    names = sorted(set(table.values()))
    hits, misses = 0, []
    print("The script names a button; press it once. Ctrl+C ends early.\n")
    try:
        for i in range(1, args.rounds + 1):
            want = random.choice(names)
            time.sleep(0.8)                       # let trailing frames of the last press pass
            sc.flush()
            sc.tag = f"quiz {i} want {want}"
            print(f"[{i:2}/{args.rounds}] press  [{want}]", flush=True)
            p = burst(sc, start_timeout=30)
            sc.tag = "idle"
            if p is None:
                print("      nothing received - skipped")
                continue
            got = table.get(p.key, "UNKNOWN")
            ok = got == want
            hits += ok
            if not ok:
                misses.append((want, got))
            print(f"      {'OK   ' if ok else 'WRONG'} {p.describe(table)}")
    except KeyboardInterrupt:
        print()
    total = hits + len(misses)
    if total:
        print(f"\n{hits}/{total} correct ({hits / total:.0%}).")
        for w, g in misses:
            print(f"  wanted {w:10} got {g}")


def do_list(args):
    table = load_table(args.db)
    for k, v in sorted(table.items()):
        print(f"  [{k}]  {v}")
    missing = [l for l in GROUP_BUTTONS if l not in table.values()]
    if missing:
        print("not learned yet: " + ", ".join(missing))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["learn", "test", "quiz", "list"])
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--channel", type=int, default=75, help="nRF24 channel (7, 45 or 75)")
    ap.add_argument("--db", default=os.path.join(HERE, "codes.json"))
    ap.add_argument("--labels", help="comma-separated labels to learn (default: unknown group buttons)")
    ap.add_argument("--rounds", type=int, default=20)
    args = ap.parse_args()

    if args.mode == "list":
        return do_list(args)

    logdir = os.path.join(HERE, "logs")
    os.makedirs(logdir, exist_ok=True)
    logpath = os.path.join(logdir, datetime.datetime.now().strftime("remote_id-%y%m%d-%H%M%S.log"))
    with open(logpath, "w", buffering=1) as log:
        sc = Scanner(args.port, log)
        try:
            sc.setup(args.channel, a0=ANCH0, a1=ANCH1)
            print(f"Scanner ready: ch{args.channel} 1M, anchors {ANCH0} / {ANCH1}. Log: {logpath}\n")
            {"learn": do_learn, "test": do_test, "quiz": do_quiz}[args.mode](sc, args)
        except KeyboardInterrupt:
            print()
        finally:
            sc.close()


if __name__ == "__main__":
    sys.exit(main())
