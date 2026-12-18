#!/usr/bin/env python3
"""Measure the remote's transmit pattern (receive only, scanner firmware).

For each of the 6 frequencies the nRF24 listens while you tap one button ~10 times. Every frame
is timestamped by the board's clock (ms). Result per frequency: frames per tap, type A frames
(byte 10 = code) and type B frames (byte 10 = 00), how long A and B last, and the gap between
frames. This becomes the transmit pattern of the nRF52840 firmware.

Listening anchor = the group byte (byte 8 = 0G), so the window shows bytes 9-12:
code, byte 10 (A/B), checksum, low nibble of byte 12 (8 = remote 1). The counter (byte 7) is
recovered from the checksum with the band constant K of the frequency (2404/2407 0x56,
2442/2445 0x7C, 2472/2475 0x9A; see docs/protocol.md). Results written before 2026-12-18 used
0x9A on every frequency; their JSON has no "seq_rule" field (see seq_corrected()).

Usage:
  PY=~/.local/share/uv/tools/platformio/bin/python
  $PY tx_pattern.py                 # remote 1, button G2 ON, group 2, 10 taps per frequency
Ctrl+C during a frequency skips it. Log: logs/txpattern-<time>.log, results: .json next to it.
"""
import argparse
import collections
import datetime
import json
import os
import queue
import re
import statistics
import sys
import threading
import time

import remote_id as r

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import lumaro_frame  # noqa: E402  (tools/lumaro_frame.py: band_k)

PKT_MS_RE = re.compile(r"P +(\d+) ch(\d+) \S+ (\w+) ([0-9A-F]{64})")
CHANNELS = [4, 7, 42, 45, 72, 75]                 # nRF24 channel = MHz - 2400
REMOTE1_SUM = sum([0x00, 0x27, 0xAB, 0x0B, 0x29, 0x2E, 0xA5])   # bytes 0-6 of remote 1
TAP_GAP_MS = 700                                  # silence that ends a tap


class TimedScanner(r.Scanner):
    """Scanner whose packet queue carries the board's millis() timestamp."""

    def _reader(self):
        buf = b""
        while not self.stop:
            buf += self.ser.read(4096)
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", errors="replace").rstrip("\r")
                stamp = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
                self.log.write(f"{stamp} [{self.tag}] {line}\n")
                m = r.STATUS_RE.search(line)
                if m:
                    self.state = dict(mode=m.group(1), ch=int(m.group(2)), rate=m.group(3),
                                      addr=m.group(4), addr2=m.group(5) or "")
                    self.status.set()
                    continue
                m = PKT_MS_RE.search(line)
                if m:
                    self.packets.put((int(m.group(1)), int(m.group(2)), m.group(3), m.group(4)))


def parse_window(addr, payload):
    """group-anchor window -> dict(b9, b10, b11, seq) or None"""
    w = r.decode(addr, payload)
    if "?" in w or w[0] != "0" or w[7] != "8":      # byte 8 high nibble 0, byte 12 = x8 (remote 1)
        return None
    b9, b10, b11 = int(w[2] + w[1], 16), int(w[4] + w[3], 16), int(w[6] + w[5], 16)
    if b10 not in (0, b9 & 0x3F):
        return None
    return dict(b9=b9, b10=b10, b11=b11)


SEQ_RULE = "band-K"                               # marks JSON results decoded with the band rule


def seq_of(f, group, mhz):
    """counter (byte 7) from the checksum: b11 = sum(b0..b10) + K(band)"""
    return (f["b11"] - lumaro_frame.band_k(mhz) - REMOTE1_SUM - group - f["b9"] - f["b10"]) & 0xFF


def seq_corrected(results, mhz, seq):
    """counter of a tap from a results JSON; old files (no seq_rule) were decoded with 0x9A"""
    if results.get("seq_rule") == SEQ_RULE:
        return seq
    return (seq + 0x9A - lumaro_frame.band_k(int(mhz))) & 0xFF


def describe_tap(t):
    a = [ms for ms, ty in t["frames"] if ty == "A"]
    b = [ms for ms, ty in t["frames"] if ty == "B"]
    ms = [x for x, _ in t["frames"]]
    return (f"seq {t['seq']:02X}  {len(ms):3d} frames (A {len(a):3d}, B {len(b):3d})  "
            f"{ms[-1] - ms[0]:4d} ms")


def listen_channel(sc, ch, anchor, group, taps_wanted, idle_s):
    sc.send(f"{ch}c")
    sc.tag = f"ch{ch}"
    sc.flush()
    taps = []
    cur = None
    last_frame = time.time()
    while len(taps) < taps_wanted:
        try:
            ms, pch, addr, payload = sc.packets.get(timeout=0.2)
        except queue.Empty:
            if cur and time.time() - last_frame > TAP_GAP_MS / 1000:
                taps.append(cur); print(f"    tap {len(taps):2d}: {describe_tap(cur)}"); cur = None
            if time.time() - last_frame > idle_s:
                print(f"    nothing for {idle_s} s, moving on")
                break
            continue
        if addr != anchor or pch != ch:
            continue
        f = parse_window(addr, payload)
        if not f:
            continue
        last_frame = time.time()
        seq = seq_of(f, group, 2400 + ch)
        typ = "A" if f["b10"] else "B"
        if cur and (seq != cur["seq"] or ms - cur["frames"][-1][0] > TAP_GAP_MS):
            taps.append(cur); print(f"    tap {len(taps):2d}: {describe_tap(cur)}"); cur = None
        if cur is None:
            cur = dict(seq=seq, code=f["b9"], frames=[])
        cur["frames"].append((ms, typ))
    if cur and len(taps) < taps_wanted:
        taps.append(cur); print(f"    tap {len(taps):2d}: {describe_tap(cur)}")
    return taps


def stats(taps):
    def med(xs):
        return round(statistics.median(xs), 1) if xs else None
    n, na, nb, da, db, dt = [], [], [], [], [], []
    gaps = collections.Counter()
    gaps_a, gaps_b = [], []
    for t in taps:
        fr = t["frames"]
        a = [ms for ms, ty in fr if ty == "A"]
        b = [ms for ms, ty in fr if ty == "B"]
        n.append(len(fr)); na.append(len(a)); nb.append(len(b))
        if len(a) > 1: da.append(a[-1] - a[0])
        if len(b) > 1: db.append(b[-1] - b[0])
        dt.append(fr[-1][0] - fr[0][0])
        for (m1, t1), (m2, t2) in zip(fr, fr[1:]):
            gaps[m2 - m1] += 1
            (gaps_a if t1 == t2 == "A" else gaps_b if t1 == t2 == "B" else []).append(m2 - m1)
    return dict(taps=len(taps), frames_med=med(n), frames_min=min(n, default=0), frames_max=max(n, default=0),
                a_frames_med=med(na), b_frames_med=med(nb), a_ms_med=med(da), b_ms_med=med(db),
                total_ms_med=med(dt), gap_a_med=med(gaps_a), gap_b_med=med(gaps_b),
                gaps_top=gaps.most_common(8))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=r.DEFAULT_PORT)
    ap.add_argument("--group", type=int, default=2, choices=[1, 2, 3, 4],
                    help="group the remote has selected (byte 8); default 2")
    ap.add_argument("--button", default="G2 ON", help="button name shown in the prompts")
    ap.add_argument("--taps", type=int, default=10)
    ap.add_argument("--channels", default=",".join(map(str, CHANNELS)))
    ap.add_argument("--idle", type=int, default=40, help="seconds without frames before moving on")
    args = ap.parse_args()
    chans = [int(c) for c in args.channels.split(",")]

    anchor = r.anchor(str(args.group), "0")           # byte 8 = 0G -> nibbles G, 0
    base = os.path.join(r.HERE, "logs", datetime.datetime.now().strftime("txpattern-%y%m%d-%H%M%S"))
    results = dict(group=args.group, button=args.button, anchor=anchor, seq_rule=SEQ_RULE, channels={})
    with open(base + ".log", "w", buffering=1) as log:
        sc = TimedScanner(args.port, log)
        try:
            sc.setup(chans[0], a0=anchor, a1=anchor)
            print(f"Scanner ready (receive only). Anchor {anchor} = group byte 0{args.group}. Log: {base}.log\n")
            print(f"First press [{args.button}] once so the remote has group {args.group} selected.")
            print("Hold the remote about 20-50 cm from the board; keep it in the same place for all frequencies.\n")
            for ch in chans:
                input(f"{2400 + ch} MHz: press Enter, then tap [{args.button}] {args.taps}x, one short tap "
                      f"about every 2 s. ")
                try:
                    taps = listen_channel(sc, ch, anchor, args.group, args.taps, args.idle)
                except KeyboardInterrupt:
                    print("    skipped"); taps = []
                s = stats(taps) if taps else dict(taps=0)
                results["channels"][2400 + ch] = dict(stats=s, taps=taps)
                print(f"  -> {2400 + ch} MHz: {s.get('taps')} taps, frames/tap {s.get('frames_med')}, "
                      f"A {s.get('a_frames_med')} / B {s.get('b_frames_med')}, gap A {s.get('gap_a_med')} ms, "
                      f"gap B {s.get('gap_b_med')} ms\n")
        except KeyboardInterrupt:
            print()
        finally:
            sc.close()
            with open(base + ".json", "w") as f:
                json.dump(results, f, indent=1)

    print("\nSummary (medians per tap):")
    print("  MHz   taps frames  A   B   A ms  B ms  total ms  gap A  gap B")
    for mhz, d in results["channels"].items():
        s = d["stats"]
        if not s.get("taps"):
            print(f"  {mhz}     0"); continue
        print(f"  {mhz}  {s['taps']:4d} {s['frames_med']:6} {s['a_frames_med']:4} {s['b_frames_med']:4} "
              f"{s['a_ms_med']!s:5} {s['b_ms_med']!s:5} {s['total_ms_med']!s:8} {s['gap_a_med']!s:6} {s['gap_b_med']!s:6}")
    print(f"\nResults: {base}.json   Log: {base}.log")


if __name__ == "__main__":
    sys.exit(main())
