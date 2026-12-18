#!/usr/bin/env python3
"""Closed-loop test of the BLE transmitter: the ESP32-S3 sends frames with a FAKE remote ID (the lamp
ignores them), the nRF24 on the same board listens and decodes them like a real remote's frames.

For each whitening offset (PDU bytes in front of the data) one short burst is sent; the offset at which
the nRF24 decodes our frames is the right one.

Usage:  PY=~/.local/share/uv/tools/platformio/bin/python ; $PY tx_selftest.py [--offsets 4-20] [--chan 0]
"""
import argparse
import collections
import datetime
import os
import sys
import time

import remote_id as r

FAKE_ID = "1234"
BLE_TO_NRF = {0: 4, 18: 42, 33: 72}          # BLE channel index -> nRF24 channel (MHz - 2400)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=r.DEFAULT_PORT)
    ap.add_argument("--offsets", default="4-20")
    ap.add_argument("--chan", type=int, default=0, choices=list(BLE_TO_NRF))
    ap.add_argument("--anon", type=int, default=0)
    ap.add_argument("--power", type=int, default=8)
    args = ap.parse_args()
    a, b = (int(x) for x in args.offsets.split("-"))
    offsets = list(range(a, b + 1))

    anc, prefix = r._remote_anchor(FAKE_ID)
    nib = FAKE_ID[1] + FAKE_ID[0] + FAKE_ID[3] + FAKE_ID[2]
    anc2 = r.anchor(nib[2], nib[3])              # second anchor, one symbol later (window: nib[3], seq ...)
    logpath = os.path.join(r.HERE, "logs", datetime.datetime.now().strftime("txtest-%y%m%d-%H%M%S.log"))
    with open(logpath, "w", buffering=1) as log:
        sc = r.Scanner(args.port, log)
        try:
            sc.setup(BLE_TO_NRF[args.chan], a0=anc, a1=anc2)   # only ID anchors (a "0 0" anchor would
                                                                # catch the preamble and block the radio)
            for cmd in (f"${FAKE_ID}F8;", f"{args.chan}w", f"{args.anon}m", f"{args.power}P", "200q", "10e"):
                sc.ser.write(cmd.encode()); time.sleep(0.3)
            print(f"nRF24 on {2400 + BLE_TO_NRF[args.chan]} MHz, fake ID {FAKE_ID}, anon {args.anon}. Log: {logpath}")
            results = []
            for k in offsets:
                sc.ser.write(f"{k}k".encode()); time.sleep(0.2)
                sc.flush()
                sc.tag = f"offset {k}"
                sc.ser.write(b"O")
                end = time.time() + 0.8
                ok, generic, seqs = 0, 0, collections.Counter()
                while time.time() < end:
                    try:
                        _, addr, payload = sc.packets.get(timeout=0.05)
                    except r.queue.Empty:
                        continue
                    wv = r.decode(addr, payload)
                    if addr == anc and wv[:2] == prefix and "?" not in wv[2:8]:
                        f = wv[2:8]
                        seq, grp, b9 = int(f[1] + f[0], 16), int(f[3] + f[2], 16), int(f[5] + f[4], 16)
                        if b9 == 0x01 and grp == 0:
                            ok += 1; seqs[seq] += 1
                    elif addr == anc2 and wv[0] == nib[3] and "?" not in wv[1:7]:
                        f = wv[1:7]
                        seq, grp, b9 = int(f[1] + f[0], 16), int(f[3] + f[2], 16), int(f[5] + f[4], 16)
                        if b9 == 0x01 and grp == 0:
                            ok += 1; seqs[seq] += 1
                    elif "?" not in wv:
                        generic += 1
                results.append((k, ok, generic))
                print(f"  offset {k:2}: {ok:3} frames decoded (seq {dict(seqs)}), {generic} other clean windows")
            best = max(results, key=lambda x: (x[1], x[2]))
            print(f"\nbest offset: {best[0]} ({best[1]} frames)" if best[1] else
                  "\nno offset worked - see log")
        except KeyboardInterrupt:
            print()
        finally:
            sc.close()


if __name__ == "__main__":
    sys.exit(main())
