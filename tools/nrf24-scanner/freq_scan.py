#!/usr/bin/env python3
"""Find the remote's exact centre frequencies (1 MHz steps, receive only, scanner firmware).

While you HOLD a button, the scanner hops quickly over the channels around the three known bands and
counts correctly decoded frames per channel. The channel with the most frames is the centre.
Why: a Bluetooth LE radio can only transmit on even MHz (2402 + 2k). If the remote's centres are
odd MHz, a BLE-based transmitter (ESP32-S3 built-in radio) is ruled out.

Usage:
  PY=~/.local/share/uv/tools/platformio/bin/python
  $PY freq_scan.py --seconds 30
Log: logs/freq-<time>.log
"""
import argparse
import collections
import datetime
import os
import sys
import time

import remote_id as r

CHANNELS = list(range(3, 12)) + list(range(41, 50)) + list(range(71, 80))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=r.DEFAULT_PORT)
    ap.add_argument("--seconds", type=float, default=30)
    ap.add_argument("--dwell", type=float, default=0.3, help="seconds per channel per round")
    args = ap.parse_args()

    good = collections.Counter()      # frames decoded via the remote-1 ID anchor
    raw = collections.Counter()       # any window via the generic "0 0" anchor (clean symbols)
    dwell = collections.Counter()
    logpath = os.path.join(r.HERE, "logs", datetime.datetime.now().strftime("freq-%y%m%d-%H%M%S.log"))
    with open(logpath, "w", buffering=1) as log:
        sc = r.Scanner(args.port, log)
        try:
            sc.setup(CHANNELS[0], a0=r.ANCH0, a1=r.ADDR0)
            input("Hold the remote ~30-50 cm from the antenna. Press Enter, then HOLD the top ON button "
                  "until told (about %d s). " % args.seconds)
            end = time.time() + args.seconds
            i = 0
            while time.time() < end:
                ch = CHANNELS[i % len(CHANNELS)]
                i += 1
                sc.tag = f"ch{ch}"
                sc.send(f"{ch}c")
                sc.flush()
                t0 = time.time()
                while time.time() - t0 < args.dwell:
                    try:
                        _, addr, payload = sc.packets.get(timeout=0.02)
                    except r.queue.Empty:
                        continue
                    if addr == r.ANCH0:
                        if r.parse_r(addr, payload):
                            good[ch] += 1
                    elif "?" not in r.decode(addr, payload):
                        raw[ch] += 1
                dwell[ch] += time.time() - t0
                print(f"\r    ch{ch:3}  {end - time.time():5.1f} s left ", end="", flush=True)
            print("\r    RELEASE." + " " * 40)
        except KeyboardInterrupt:
            print()
        finally:
            sc.close()

    print("\nchannel  MHz   frames/s (ID anchor)  windows/s (generic)")
    for ch in CHANNELS:
        d = dwell[ch] or 1
        g, w = good[ch] / d, raw[ch] / d
        print(f"  {ch:3}   {2400 + ch}   {g:7.1f} {'#' * int(g / 2):30} {w:7.1f}")
        if ch in (11, 49):
            print()
    for band in (CHANNELS[0:9], CHANNELS[9:18], CHANNELS[18:27]):
        best = max(band, key=lambda c: good[c] / (dwell[c] or 1))
        print(f"band {2400 + band[0]}-{2400 + band[-1]} MHz: peak at {2400 + best} MHz "
              f"({'even' if best % 2 == 0 else 'ODD'})")
    print(f"\nLog: {logpath}")


if __name__ == "__main__":
    sys.exit(main())
