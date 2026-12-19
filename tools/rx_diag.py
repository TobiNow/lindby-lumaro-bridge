#!/usr/bin/env python3
"""Receive check for the nRF52840 board: does it hear the original remote?

The board (firmware/nrf52840-transmitter) only listens here; this script never sends a frame.
It uses the board's diagnostic commands (rxcfg, rxraw, rxstat) and decodes the raw packets on the
PC as well, independently of the board's own decoder, in both payload bit orders.

  PY=~/.local/share/uv/tools/platformio/bin/python
  $PY tools/rx_diag.py listen          # live: shows every remote frame the board hears (Ctrl+C ends)
  $PY tools/rx_diag.py scan            # tries all 32 receive variants, 4 s each, then a table
  $PY tools/rx_diag.py bursts          # timing fingerprint of the remote on 2407 MHz (best "does it hear it" test)
  $PY tools/rx_diag.py chips           # short 2-byte syncs (also trigger on noise): is the remote's chip data in it?
  $PY tools/rx_diag.py level           # signal level 2400-2480 MHz: 10 s without, 10 s with remote presses
  $PY tools/rx_diag.py ble             # receive ordinary Bluetooth advertising (proves the receive path)
  $PY tools/rx_diag.py selftest        # PC only: the raw-packet decoder on simulated packets

Options: --mhz (receive frequency; 2404, bursts: 2407), --seconds (scan: per variant, default 4),
         --cfg "ble sfd 0" (listen: receive variant), --port /dev/... (found automatically)

While "scan" or "listen" runs: press buttons on the remote, about 30 cm to 1 m from the board.
Best: hold ON for ~3 s, release, hold again, ... (the lamp stays on, nothing changes).

Log: tools/nrf24-scanner/logs/rxdiag-<time>.log
"""
import argparse
import datetime
import glob
import os
import queue
import random
import re
import sys
import threading
import time

import lumaro_frame as lf

HERE = os.path.dirname(os.path.abspath(__file__))
LOGDIR = os.path.join(HERE, "nrf24-scanner", "logs")
HEX = "0123456789ABCDEF"
CODES = {0x01: "ON", 0x09: "OFF", 0x10: "10%", 0x16: "20%", 0x1A: "50%", 0x1D: "75%", 0x1F: "CDL",
         0x02: "DL", 0x17: "CW", 0x1B: "WW", 0x1E: "M ON", 0x0A: "M OFF", 0x11: "+", 0x18: "-",
         0x03: "colder", 0x0B: "night", 0x12: "warmer", 0x1C: "ED", 0x04: "lock", 0x13: "timer 10",
         0x0D: "timer 20", 0x0E: "timer 30", 0x0F: "timer 60", 0x0C: "G1 ON", 0x19: "G1 OFF",
         0x05: "G2 ON", 0x14: "G2 OFF", 0x06: "G3 ON", 0x15: "G3 OFF", 0x07: "G4 ON", 0x08: "G4 OFF"}
REMOTES = {"2EA5": "remote 1", "5F29": "remote 2"}
VARIANTS = [(m, s, o, p) for p in ("norm", "inv") for s in ("sfd", "pre") for m in ("ble", "nrf") for o in range(4)]
RAW_RE = re.compile(r"^raw mhz (\d+) rssi (-?\d+) cfg (\w+) (\w+) (\d) (?:(inv) )?([0-9A-F]+)")
RX_RE = re.compile(r"^rx id (\w{4}) seq (\w\w) group (\d) code (\w\w) b10 (\w\w) b12 (\w\w) rssi (-?\d+)"
                   r"(?: k (\w\w) mhz (\d+))?")
STAT_RE = re.compile(r"^ok rxstat syncs (\d+) valid (\d+) shown (\d+)")


# ---------------------------------------------------------------- PC decoder for raw packets
def _bits(data):
    return "".join(f"{b:08b}" for b in data)


def _onair(nibbles):
    out = []
    for i, s in enumerate(nibbles):
        c = lf.chips(s)
        if i + 1 < len(nibbles) and ((s in lf.FLIPSET) != (nibbles[i + 1] in lf.FLIPSET)):
            c = c[:-1] + ("1" if c[-1] == "0" else "0")
        out.append(c)
    return "".join(out)


SYNC_BYTES = {
    "sfd": bytes(int(_onair("07AF")[32 + 8 * i:40 + 8 * i], 2) for i in range(5)),   # symbol 7 + 8 chips of A
    "pre": bytes(int(_onair("00")[8 * i:8 * i + 8], 2) for i in range(5)),           # symbol 0 + 8 chips of 0
}
SFD_PAT = _onair("7AF0")[:127]                # SFD + PHR; the last chip depends on the next symbol
SYM = {n: lf.chips(n)[:31] for n in HEX}      # compare without the last chip


def _bitrev(b):
    return int(f"{b:08b}"[::-1], 2)


def decode_raw(sync, raw, payload_bitrev=False, max_pat_err=12, max_sym_err=6):
    """sync type ('sfd'/'pre') + raw bytes after the sync -> list of (mac bytes, offset).
    The stream is the sync chips followed by the payload (each byte reversed if payload_bitrev)."""
    pay = bytes(_bitrev(b) for b in raw) if payload_bitrev else raw
    syncb = bytes.fromhex(sync[1:]) if sync.startswith("x") else SYNC_BYTES[sync]
    bits = _bits(syncb) + _bits(pay)
    found = []
    need = 128 + 30 * 32
    off = 0
    while off + need <= len(bits) + 1:
        seg = bits[off:off + 127]
        if sum(a != b for a, b in zip(seg, SFD_PAT)) <= max_pat_err:
            nib = []
            p = off + 128
            for _ in range(30):
                blk = bits[p:p + 31]
                if len(blk) < 31:
                    break
                err, n = min((sum(a != b for a, b in zip(blk, c)), n) for n, c in SYM.items())
                if err > max_sym_err:
                    break
                nib.append(n)
                p += 32
            if len(nib) == 30:
                mac = bytes(int(nib[2 * i + 1] + nib[2 * i], 16) for i in range(15))
                if lf.crc_kermit(mac[:13]) == mac[13] | (mac[14] << 8):
                    found.append((mac, off))
                    off += need
                    continue
        off += 1
    return found


def describe(mac, rssi=None, mhz=None):
    rid = mac[5:7].hex().upper()
    code = mac[9]
    stage = " (long hold)" if code & 0xC0 == 0xC0 else " (hold)" if code & 0x80 else ""
    k = lf.checksum_k(mac)
    band = {0x56: "2404/2407", 0x7C: "2442/2445", 0x9A: "2472/2475"}.get(k, "?")
    s = (f"{REMOTES.get(rid, 'ID ' + rid)}: {CODES.get(code & 0x3F, '?')}{stage}, group {mac[8]}, "
         f"counter {mac[7]:02X}, K {k:02X} (band {band})")
    if rssi is not None:
        s += f", {rssi} dBm"
    if mhz:
        s += f", heard on {mhz} MHz"
    return s


# ---------------------------------------------------------------- serial
class Board:
    def __init__(self, port, log):
        import serial
        self.ser = serial.Serial(port, 115200, timeout=0.1)
        self.log = log
        self.lines = queue.Queue()
        self.alive = True
        threading.Thread(target=self._reader, daemon=True).start()
        time.sleep(1.0)

    def _reader(self):
        buf = b""
        while self.alive:
            try:
                buf += self.ser.read(4096)
            except Exception:
                break
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode(errors="replace").strip()
                if text:
                    self.log.write(f"{datetime.datetime.now():%H:%M:%S.%f} {text}\n")
                    self.lines.put(text)

    def send(self, cmd):
        self.log.write(f"{datetime.datetime.now():%H:%M:%S.%f} > {cmd}\n")
        self.ser.write((cmd + "\n").encode())

    def ask(self, cmd, pattern, timeout=2.0):
        """send cmd, return the first answer line matching pattern (other lines are put back)"""
        self.send(cmd)
        end = time.time() + timeout
        keep = []
        try:
            while time.time() < end:
                try:
                    l = self.lines.get(timeout=0.1)
                except queue.Empty:
                    continue
                m = re.search(pattern, l)
                if m:
                    return m
                keep.append(l)
            return None
        finally:
            for l in keep:
                self.lines.put(l)

    def drain(self):
        while True:
            try:
                self.lines.get_nowait()
            except queue.Empty:
                return

    def collect(self, cmd, end_pattern, timeout):
        """send cmd, return (all lines up to and including the line matching end_pattern, match)"""
        self.drain()                                  # old lines must not be taken for the answer
        self.send(cmd)
        got = []
        end = time.time() + timeout
        while time.time() < end:
            try:
                l = self.lines.get(timeout=0.2)
            except queue.Empty:
                continue
            got.append(l)
            m = re.search(end_pattern, l)
            if m:
                return got, m
        return got, None

    def close(self):
        self.alive = False
        try:
            self.send("rxraw off")
            time.sleep(0.2)
        finally:
            self.ser.close()


def find_port():
    hits = [p for p in glob.glob("/dev/serial/by-id/*") if re.search(r"nRF52840|nice_nano|Feather", p)]
    return hits[0] if hits else None


def handle_line(line, seen, quiet=False):
    """-> (kind, text): 'board' = decoded by the board, 'pc' = decoded on the PC from a raw packet"""
    m = RX_RE.match(line)
    if m:
        return "board", line
    m = RAW_RE.match(line)
    if m:
        mhz, rssi, sync, raw = int(m.group(1)), int(m.group(2)), m.group(4), bytes.fromhex(m.group(7))
        if m.group(6):                      # received with inverted polarity: invert back
            raw = bytes(b ^ 0xFF for b in raw)
        for rev in (False, True):
            frames = decode_raw(sync, raw, rev)
            if frames:
                mac = frames[0][0]
                return ("pc" if not rev else "pc-rev"), describe(mac, rssi, mhz) + (" [payload bits reversed]" if rev else "")
        return "raw", f"sync match, packet not decodable ({rssi} dBm)"
    return None, line


# ---------------------------------------------------------------- commands
def cmd_selftest():
    rng = random.Random(1)
    ok = total = 0
    for t in range(60):
        rid = rng.choice([bytes.fromhex("2EA5"), bytes.fromhex("5F29")])
        mhz = rng.choice([2404, 2442, 2475])
        mac = lf.build_mac(rid, 0xF8, rng.randrange(256), rng.randrange(5), rng.choice([0x01, 0xC1, 0x91, 0x14]),
                           0x01, lf.band_k(mhz))
        chips = lf.chip_bytes(mac)
        sync = "sfd" if t % 2 == 0 else "pre"
        start = 32 + 5 if sync == "sfd" else 5                     # bytes after the sync pattern
        raw = bytearray(chips[start:start + 168])
        raw += bytes(rng.randrange(256) for _ in range(168 - len(raw)))
        for _ in range(t % 25):                                    # chip errors
            i = rng.randrange(len(raw) * 8)
            raw[i // 8] ^= 0x80 >> (i % 8)
        rev = t % 3 == 0                                           # radio stored payload LSB first
        if rev:
            raw = bytearray(_bitrev(b) for b in raw)
        got = decode_raw(sync, bytes(raw), rev)
        total += 1
        ok += bool(got) and got[0][0] == mac
    noise = sum(bool(decode_raw("sfd", bytes(rng.randrange(256) for _ in range(168)))) for _ in range(30))
    print(f"rx_diag selftest: {ok}/{total} simulated packets decoded (0-24 chip errors, both syncs, both "
          f"payload bit orders); false frames from 30 noise packets: {noise}")
    return 0 if ok == total and noise == 0 else 1


def open_board(args):
    port = args.port or find_port()
    if not port:
        sys.exit("nRF52840 board not found (USB serial). Plug it in or give --port.")
    os.makedirs(LOGDIR, exist_ok=True)
    path = os.path.join(LOGDIR, f"rxdiag-{datetime.datetime.now():%y%m%d-%H%M%S}.log")
    log = open(path, "w", buffering=1)
    print(f"board: {port}\nlog:   {path}")
    b = Board(port, log)
    # the board may still be busy with a measurement of an earlier run (up to a minute): wait for it
    for _ in range(10):
        b.drain()
        if b.ask("status", r"^ok status", 2):
            break
    else:
        sys.exit("the board does not answer 'status' - is firmware/nrf52840-transmitter on it?")
    b.drain()
    if not b.ask(f"rxfreq {args.mhz}", r"^ok status", 3):
        sys.exit(f"the board did not accept 'rxfreq {args.mhz}'")
    return b


def cmd_listen(args):
    b = open_board(args)
    b.ask(f"rxcfg {args.cfg}", r"^ok status")
    b.ask("rxraw on", r"^ok status")
    b.ask("rxstat clear", r"^ok rxstat")
    print(f"\nListening on {args.mhz} MHz, receive variant '{args.cfg}'. Press remote buttons now. Ctrl+C ends.\n"
          "Every 3 s a counter line shows whether the board saw anything at all (syncs).\n")
    seen = set()
    last_stat = time.time()
    try:
        while True:
            try:
                line = b.lines.get(timeout=0.2)
            except queue.Empty:
                line = None
            if line:
                kind, text = handle_line(line, seen)
                if kind == "board":
                    print(f"  [board decoded] {text}")
                elif kind in ("pc", "pc-rev"):
                    key = text.split(" dBm")[0]
                    if key not in seen:
                        seen.add(key)
                        print(f"  [PC decoded]    {text}")
                elif kind == "raw":
                    print(f"  [raw]           {text}")
            if time.time() - last_stat > 3:
                last_stat = time.time()
                m = b.ask("rxstat", STAT_RE.pattern, 1.5)
                if m:
                    print(f"  ... board counters: sync matches {m.group(1)}, valid frames {m.group(2)}")
    except KeyboardInterrupt:
        print()
    finally:
        b.close()


def cmd_scan(args):
    b = open_board(args)
    print(f"\nScan: {len(VARIANTS)} receive variants on {args.mhz} MHz, {args.seconds:g} s each "
          f"(~{len(VARIANTS) * (args.seconds + 1):.0f} s).")
    input("Get the remote ready. Press Enter, then keep holding ON for ~3 s, release, hold again, ... "
          "until the table appears. ")
    rows = []
    try:
        for i, (mode, sync, order, pol) in enumerate(VARIANTS, 1):
            cfgs = f"{mode} {sync} {order} {pol}"
            b.ask(f"rxcfg {cfgs}", r"^ok status")
            b.ask("rxraw on", r"^ok status")
            b.ask("rxstat clear", r"^ok rxstat")
            b.drain()
            pc = pc_rev = raw_n = 0
            example = ""
            end = time.time() + args.seconds
            while time.time() < end:
                try:
                    line = b.lines.get(timeout=0.2)
                except queue.Empty:
                    continue
                kind, text = handle_line(line, set())
                if kind == "pc":
                    pc += 1
                    example = example or text
                elif kind == "pc-rev":
                    pc_rev += 1
                    example = example or text
                elif kind == "raw":
                    raw_n += 1
            m = b.ask("rxstat", STAT_RE.pattern, 1.5)
            syncs, valid = (int(m.group(1)), int(m.group(2))) if m else (-1, -1)
            rows.append((cfgs, syncs, valid, pc, pc_rev, raw_n, example))
            print(f"  {i:2d}/{len(VARIANTS)} {cfgs:15s} sync matches {syncs:5d}  board-valid {valid:4d}  "
                  f"PC-decoded {pc + pc_rev:3d}" + (f"  -> {example}" if example else ""))
    except KeyboardInterrupt:
        print("\n(stopped)")
    finally:
        b.ask("rxcfg ble sfd 0 norm", r"^ok status")
        b.close()
    print("\nVariant          sync matches  board-valid  PC-decoded (normal / payload reversed)")
    for cfgs, syncs, valid, pc, pc_rev, raw_n, _ in rows:
        print(f"  {cfgs:15s} {syncs:12d}  {valid:11d}  {pc:5d} / {pc_rev}")
    good = [r for r in rows if r[2] > 0 or r[3] > 0 or r[4] > 0]
    if good:
        best = max(good, key=lambda r: (r[2], r[3] + r[4]))
        print(f"\nBest variant: '{best[0]}' -> please tell Claude this table.")
    elif any(r[1] > 0 for r in rows):
        print("\nSync matches but no decodable frame -> please tell Claude this table (the log has the raw packets).")
    else:
        print("\nNo variant matched at all -> please tell Claude; the next suspects are frequency and signal level.")
    print("The board is back on 'ble sfd 0 norm' (the normal setting).")


LUMARO_MHZ = (2404, 2407, 2442, 2445, 2472, 2475)
RSSI_RE = re.compile(r"^rssi (\d+) max (-?\d+) mean (-?\d+) hot (\d+)")


def rssi_run(b, secs):
    lines, m = b.collect(f"rssi {secs}", r"^ok rssi|^err", secs + 15)
    if not m or m.group(0).startswith("err"):
        sys.exit("no answer to 'rssi': " + (lines[-1] if lines else "nothing"))
    res = {}
    for l in lines:
        r = RSSI_RE.match(l)
        if r:
            res[int(r.group(1))] = (int(r.group(2)), int(r.group(3)), int(r.group(4)))
    return res


def cmd_level(args):
    b = open_board(args)
    secs = int(args.seconds or 10)
    try:
        input(f"\nStep 1/2: do NOT press the remote. Press Enter, then wait {secs} s (background level). ")
        quiet = rssi_run(b, secs)
        input(f"Step 2/2: press Enter, then keep holding ON ~3 s, release, hold again ... for {secs} s "
              "(remote 30 cm - 1 m from the board). ")
        print("  measuring ...")
        loud = rssi_run(b, secs)
    finally:
        b.close()
    print("\n MHz    max dBm without/with   hot samples without/with   (* = frequency the remote uses)")
    rises = []
    for f in sorted(loud):
        q, l = quiet.get(f, (-200, 0, 0)), loud[f]
        d = l[0] - q[0]
        hot_up = l[2] >= 3 * q[2] + 30          # clearly more strong samples than without the remote
        rises.append((d, f, hot_up))
        mark = "*" if f in LUMARO_MHZ else " "
        flag = "  <- rise" if d >= 10 or hot_up else ""
        print(f" {f}{mark}   {q[0]:5d} / {l[0]:5d}          {q[2]:7d} / {l[2]:<7d}{flag}")
    lum = [(d, f, h) for d, f, h in rises if f in LUMARO_MHZ]
    other = sorted(d for d, f, h in rises if f not in LUMARO_MHZ)
    med = other[len(other) // 2] if other else 0
    up = [f for d, f, h in lum if d >= med + 10 or h]
    print(f"\nRemote frequencies with a clear rise: {', '.join(map(str, up)) or 'none'} "
          f"(of {', '.join(map(str, LUMARO_MHZ))}); typical max rise elsewhere {med:+d} dB.")
    print("Largest max rises: " + ", ".join(f"{f} MHz {d:+d} dB" for d, f, h in sorted(rises, reverse=True)[:6]))
    if len(up) >= 4:
        print("-> The board hears the remote's signal on its frequencies: antenna and frequency are fine,\n"
              "   the problem is in how the receiver syncs/decodes. Please tell Claude this result.")
    elif up:
        print("-> Some remote frequencies rise, others not. Please tell Claude this result.")
    else:
        print("-> No clear rise at the remote frequencies. Please tell Claude this result.")


BURST_RE = re.compile(r"^burst (\d+) (\d+) (-?\d+)")
ROUND_US = 8160


def bursts_run(b, secs, mhz, thr):
    lines, m = b.collect(f"bursts {secs} {mhz} {thr}", r"^ok bursts|^err", secs + 20)
    if not m or m.group(0).startswith("err"):
        sys.exit("no answer to 'bursts': " + (lines[-1] if lines else "nothing"))
    return [tuple(map(int, r.groups())) for r in map(BURST_RE.match, lines) if r]


def burst_summary(bl):
    """-> (all, remote-like length, remote-like with an 8.16 ms grid neighbour, max dBm of those)"""
    like = [x for x in bl if 1150 <= x[1] <= 1500]
    grid = set()
    for i in range(len(like)):
        for j in range(i + 1, len(like)):
            g = like[j][0] - like[i][0]
            if g > 100000:
                break
            k = round(g / ROUND_US)
            if k >= 1 and abs(g - k * ROUND_US) <= 150:
                grid.update((i, j))
    lv = [like[i][2] for i in grid]
    return len(bl), len(like), len(grid), (max(lv) if lv else None)


def cmd_bursts(args):
    mhz = args.mhz or 2407
    secs = int(args.seconds or 10)
    thr = args.thr
    b = open_board(args)
    try:
        input(f"\nStep 1/2: do NOT press the remote. Press Enter, then wait {secs} s (background on {mhz} MHz). ")
        quiet = bursts_run(b, secs, mhz, thr)
        input(f"Step 2/2: press Enter, then keep holding ON ~3 s, release, hold again ... for {secs} s "
              "(remote 30 cm - 1 m from the board). ")
        print("  measuring ...")
        loud = bursts_run(b, secs, mhz, thr)
    finally:
        b.close()
    print(f"\nEnergy bursts on {mhz} MHz (>= {thr} dBm). The remote: bursts of ~1340 us every 8160 us.")
    print("                  all bursts   ~1.34 ms long   ...and on the 8.16 ms grid   level")
    res = {}
    for name, bl in (("without remote", quiet), ("with remote", loud)):
        a, like, grid, lv = burst_summary(bl)
        res[name] = grid
        print(f"  {name:15s} {a:10d}   {like:13d}   {grid:26d}   {'' if lv is None else f'{lv} dBm'}")
    hist = {}
    for _, ln, _ in loud:
        hist[min(ln // 100, 30)] = hist.get(min(ln // 100, 30), 0) + 1
    print("  burst lengths with remote (100 us bins): " +
          ", ".join(f"{k * 100}{'+' if k == 30 else ''}: {v}" for k, v in sorted(hist.items())))
    if res["with remote"] >= 20 and res["with remote"] >= 5 * res["without remote"] + 5:
        print("\n-> The board clearly picks up the remote's signal on this frequency (right length, right\n"
              "   rhythm). Antenna and frequency are fine; the problem is the sync/demodulation.\n"
              "   Please tell Claude this result.")
    elif res["with remote"] > res["without remote"]:
        print("\n-> Weak or unclear sign of the remote. Try again closer (20-30 cm) and tell Claude the result.")
    else:
        print("\n-> No sign of the remote's bursts on this frequency. Please tell Claude this result.")


SYM31 = [int(lf.chips(n)[:31], 2) for n in HEX]


def symbol_hits(raw):
    """32-chip symbol words (any of the 16, <= 2 chip errors, last chip ignored) found in raw bytes,
    for the 4 readings: as received, each byte bit-reversed, inverted, both -> list of 4 counts"""
    res = []
    for inv in (False, True):
        for rev in (False, True):
            d = bytes((_bitrev(b) if rev else b) ^ (0xFF if inv else 0) for b in raw)
            v = int.from_bytes(d, "big")
            nb = len(d) * 8
            hits = 0
            pos = 0
            while pos + 31 <= nb:
                w = (v >> (nb - pos - 31)) & 0x7FFFFFFF
                if any(bin(w ^ c).count("1") <= 2 for c in SYM31):
                    hits += 1
                    pos += 32
                else:
                    pos += 1
            res.append(hits)
    return res


CHIP_VARIANTS = [(m, x) for x in ("C0EF", "3F10", "5CD9", "00AA") for m in ("ble", "nrf")]


def chips_phase(b, secs):
    rows = []
    for mode, x in CHIP_VARIANTS:
        b.ask(f"rxcfg {mode} sync {x} 0 norm", r"^ok status")
        b.ask("rxraw on", r"^ok status")
        b.ask("rxstat clear", r"^ok rxstat")
        b.drain()                                     # no packets of the previous setting
        raws, frames = [], 0
        end = time.time() + secs
        while time.time() < end:
            try:
                line = b.lines.get(timeout=0.2)
            except queue.Empty:
                continue
            m = RAW_RE.match(line)
            if m:
                raw = bytes.fromhex(m.group(7))
                raws.append(raw)
                frames += any(decode_raw("x" + x, raw, rev) for rev in (False, True))
        m = b.ask("rxstat", STAT_RE.pattern, 1.5)
        syncs = int(m.group(1)) if m else -1
        hits = [0, 0, 0, 0]
        with_hits = 0
        for raw in raws:
            h = symbol_hits(raw)
            hits = [a + c for a, c in zip(hits, h)]
            with_hits += max(h) >= 3
        rows.append((f"{mode} x{x}", syncs / secs, len(raws), with_hits, hits, frames))
        print(f"    {mode} sync {x}: {syncs / secs:7.1f} syncs/s, {len(raws)} raw packets, "
              f"{with_hits} with remote symbols, frames {frames}")
    return rows


def cmd_chips(args):
    secs = args.seconds or 4
    b = open_board(args)
    try:
        input(f"\nStep 1/2: do NOT press the remote. Press Enter ({len(CHIP_VARIANTS)} settings x {secs:g} s). ")
        quiet = chips_phase(b, secs)
        input(f"\nStep 2/2: press Enter, then keep holding ON ~3 s, release, hold again ... until the table "
              "appears (remote 30 cm - 1 m). ")
        loud = chips_phase(b, secs)
    finally:
        b.ask("rxcfg ble sfd 0 norm", r"^ok status")
        b.close()
    print(f"\n2-byte syncs on {args.mhz} MHz. 'remote symbols' = raw packets containing >= 3 of the remote's"
          "\n32-chip words; symbol words found: as received / bytes bit-reversed / inverted / both.")
    print("  setting       syncs/s without  with   packets with remote symbols   symbol words (with remote)")
    for q, l in zip(quiet, loud):
        print(f"  {l[0]:12s}  {q[1]:13.1f}  {l[1]:6.1f}   {l[3]:3d} of {l[2]:3d} (without: {q[3]} of {q[2]})"
              f"        {' / '.join(map(str, l[4]))}")
    any_sym = sum(l[3] for l in loud)
    drop = all(l[1] < 0.3 * q[1] for q, l in zip(quiet, loud) if q[1] > 2)
    if any_sym:
        print("\n-> The board demodulates the remote's chips. Please tell Claude this table.")
    elif drop:
        print("\n-> While the remote sends, the board stops matching even noise and finds none of the remote's\n"
              "   chips: its receiver does not lock onto this signal. Please tell Claude this table.")
    else:
        print("\n-> No remote chips found. Please tell Claude this table.")


def cmd_ble(args):
    b = open_board(args)
    secs = int(args.seconds or 10)
    print(f"\nListening for ordinary Bluetooth (BLE) advertising, {secs} s per channel 37, 38, 39.\n"
          "Phones, watches, headphones, TVs, PCs send these all the time. Nothing to press.")
    total = 0
    try:
        for ch in (37, 38, 39):
            lines, m = b.collect(f"bletest {secs} {ch}", r"^ok bletest .*crc-ok (\d+) crc-err (\d+)|^err", secs + 10)
            for l in lines:
                if l.startswith("ble addr"):
                    print("   " + l)
            if not m or m.group(0).startswith("err"):
                print(f"  channel {ch}: no answer ({lines[-1] if lines else 'nothing'})")
                continue
            ok, bad = int(m.group(1)), int(m.group(2))
            total += ok
            print(f"  channel {ch}: {ok} packets with correct checksum, {bad} with checksum error")
    finally:
        b.close()
    if total:
        print("\n-> The board receives normal Bluetooth packets: the receive path (radio, antenna, firmware\n"
              "   mechanics) works. Please tell Claude this result.")
    else:
        print("\n-> Not a single Bluetooth packet. Either there is no BLE device nearby (switch on Bluetooth\n"
              "   on your phone and open its Bluetooth settings), or the board's receive path is broken.")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["listen", "scan", "bursts", "chips", "level", "ble", "selftest"])
    ap.add_argument("--port")
    ap.add_argument("--mhz", type=int, default=None)
    ap.add_argument("--seconds", type=float, default=None)
    ap.add_argument("--thr", type=int, default=-75, help="bursts: level threshold in dBm")
    ap.add_argument("--cfg", default="ble sfd 0")
    args = ap.parse_args()
    if args.cmd == "selftest":
        return cmd_selftest()
    if args.mhz is None:
        args.mhz = 2407 if args.cmd == "bursts" else 2404
    if args.cmd == "scan" and args.seconds is None:
        args.seconds = 4
    {"listen": cmd_listen, "scan": cmd_scan, "bursts": cmd_bursts, "chips": cmd_chips, "level": cmd_level, "ble": cmd_ble}[args.cmd](args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
