#!/usr/bin/env python3
"""Read a complete remote frame by "walking" the receive anchor through it (receive only).

The nRF24 only sees 8 symbols after a 40-chip address match. We know the frame start
(SFD 7A, length F0, then 0 0 7 2 B A B 0 9). The script sets the address to the chips of two
already known symbols near the end of what is known, collects the windows that follow, checks
that they overlap with the known part, appends the new symbols and repeats - until the whole
frame (length from the PHR) plus the CRC is read. Two anchors run at once (pipe 0 and pipe 1).

Hold ONE button down for the whole walk (about 20-40 s), so all frames are identical.
At the end the frame is printed as bytes and checked against common CRC-16 variants.

Usage:
  PY=~/.local/share/uv/tools/platformio/bin/python
  $PY walk_frame.py                                # default button list
  $PY walk_frame.py --labels "ON (G1),G2 ON" --step 3
  $PY walk_frame.py --start 7AF0 --labels "ON remote 2"   # unknown remote: read the header as well
Results: walks.json, raw log logs/walk-<time>.log
"""
import argparse
import collections
import datetime
import json
import os
import sys
import time

import remote_id as r

KNOWN_START = "7AF00072BAB09"      # from SFD: SFD 7A, PHR F0 (=15 bytes), MAC 0 0 7 2 B A B 0 9 ...
DEFAULT_LABELS = "G1 ON,ON (G1),+ (G1),G1 OFF,G2 ON,ON (G2),+ (G2)"


anchor = r.anchor


def collect(sc, seconds):
    sc.flush()
    end = time.time() + seconds
    out = []
    while time.time() < end:
        try:
            _, addr, payload = sc.packets.get(timeout=0.1)
        except r.queue.Empty:
            continue
        out.append((addr, r.decode(addr, payload)))
    return out


def walk(sc, step_s, max_steps, verbose, start=KNOWN_START):
    known = start
    need = 4 + 2 * 0x0F                      # SFD + PHR + MAC nibbles (PHR length 0x0F)
    for step in range(max_steps):
        if len(known) >= need:
            break
        # pipe 0: anchor (k[-4],k[-3]) -> window shows k[-3:] + 5 new; pipe 1: (k[-3],k[-2]) -> +6 new
        a0 = anchor(known[-4], known[-3])
        a1 = anchor(known[-3], known[-2])
        sc.send(f"@{a0};")
        sc.send(f"&{a1};")
        sc.tag = f"walk step {step} known {known}"
        wins = collect(sc, step_s)
        votes = collections.defaultdict(collections.Counter)   # absolute position -> nibble votes
        used = 0
        for addr, w in wins:
            back = 3 if addr == a0 else 2
            if w[:back] != known[-back:]:
                continue                                       # anchor matched somewhere else
            used += 1
            for i, ch in enumerate(w[back:]):
                if ch != "?":
                    votes[len(known) + i][ch] += 1
        new = ""
        pos = len(known)
        while pos in votes:
            (ch, n), total = votes[pos].most_common(1)[0], sum(votes[pos].values())
            if n < 3 or n < 0.6 * total:
                break
            new += ch
            pos += 1
        if verbose:
            print(f"      step {step}: {len(wins)} windows, {used} fit; known ...{known[-6:]} + {new or '-'}")
        if not new:
            print(f"      no progress at position {len(known)} - still holding the button?")
            return known, False
        known += new
    return known, len(known) >= need


def to_bytes(nibbles):
    """low nibble first on air"""
    return bytes(int(nibbles[i + 1] + nibbles[i], 16) for i in range(0, len(nibbles) - 1, 2))


def crc16(data, poly, init, refin, xorout=0):
    crc = init
    for b in data:
        if refin:
            crc ^= b
            for _ in range(8):
                crc = (crc >> 1) ^ poly if crc & 1 else crc >> 1
        else:
            crc ^= b << 8
            for _ in range(8):
                crc = ((crc << 1) ^ poly) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc ^ xorout


CRCS = {"802.15.4 (KERMIT)": (0x8408, 0x0000, True), "X25/MCRF4XX": (0x8408, 0xFFFF, True),
        "XMODEM": (0x1021, 0x0000, False), "CCITT-FALSE": (0x1021, 0xFFFF, False)}


def crc_report(frame):
    mac = to_bytes(frame[4:4 + 30])
    if len(mac) < 15:
        return "frame incomplete"
    body, fcs = mac[:-2], mac[-2:]
    hits = []
    for name, (poly, init, refin) in CRCS.items():
        for xo in (0, 0xFFFF):
            c = crc16(body, poly, init, refin, xo)
            for order, val in (("lo-first", bytes([c & 0xFF, c >> 8])), ("hi-first", bytes([c >> 8, c & 0xFF]))):
                if val == fcs:
                    hits.append(f"{name} xorout {xo:04X} {order}")
    return "CRC match: " + "; ".join(hits) if hits else f"no CRC-16 variant matches FCS {fcs.hex()}"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=r.DEFAULT_PORT)
    ap.add_argument("--channel", type=int, default=75)
    ap.add_argument("--labels", default=DEFAULT_LABELS)
    ap.add_argument("--step", type=float, default=3.0, help="seconds per anchor step")
    ap.add_argument("--start", default=KNOWN_START,
                    help="known nibbles from the SFD on; use 7AF0 to read an unknown remote's header too")
    ap.add_argument("--out", default=os.path.join(r.HERE, "walks.json"))
    args = ap.parse_args()

    logpath = os.path.join(r.HERE, "logs", datetime.datetime.now().strftime("walk-%y%m%d-%H%M%S.log"))
    results = json.load(open(args.out)) if os.path.exists(args.out) else []
    with open(logpath, "w", buffering=1) as log:
        sc = r.Scanner(args.port, log)
        try:
            sc.setup(args.channel)
            print(f"Scanner ready (ch{args.channel} 1M). Log: {logpath}")
            print("For each button: press Enter, then HOLD the button down until the script says RELEASE.\n")
            for label in [l.strip() for l in args.labels.split(",")]:
                ans = input(f"Next: [{label}]   Enter = start, s = skip, q = quit: ").strip().lower()
                if ans == "q":
                    break
                if ans == "s":
                    continue
                print(f"    >>> HOLD [{label}] now and keep holding <<<", flush=True)
                time.sleep(1.0)
                frame, ok = walk(sc, args.step, 14, verbose=True, start=args.start)
                sc.tag = "idle"
                print("    RELEASE.")
                mac = frame[4:]
                print(f"    frame (nibbles from SFD): {frame}")
                print(f"    MAC bytes: {to_bytes(mac).hex(' ')}" + ("" if ok else "   (incomplete)"))
                if ok:
                    print(f"    {crc_report(frame)}")
                results.append({"label": label, "frame": frame, "complete": ok,
                                "time": datetime.datetime.now().isoformat(timespec="seconds")})
                with open(args.out, "w") as f:
                    json.dump(results, f, indent=1)
                print()
        except KeyboardInterrupt:
            print()
        finally:
            sc.close()
    print(f"Saved to {args.out}")


if __name__ == "__main__":
    sys.exit(main())
