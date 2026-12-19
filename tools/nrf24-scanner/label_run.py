#!/usr/bin/env python3
"""Labelled button capture for the nRF24 scanner firmware (receive only).

Listens on ONE channel with the remote's sync word and asks you to press one button at a time.
For each button it shows the distinct packet starts (first N bytes after the sync) with counts,
and logs everything to logs/label-<time>.log.

Usage (PlatformIO Python, has pyserial):
  ~/.local/share/uv/tools/platformio/bin/python label_run.py
  ... --channel 50 --seconds 5 --buttons "G1 ON,G1 OFF,On"
"""
import argparse
import collections
import datetime
import os
import re
import sys
import threading
import time

import serial

DEFAULT_PORT = "/dev/ttyACM0"   # or the stable name: ls /dev/serial/by-id/ (pass it with --port)
DEFAULT_BUTTONS = ("G1 ON,G1 OFF,G2 ON,G2 OFF,G3 ON,G3 OFF,G4 ON,G4 OFF,"
                   "On (top),Off (top),G1 ON,G1 ON (hold 3 s)")
STATUS_RE = re.compile(r"# mode (\w+)\s+ch (\d+) .*rate (\w+)\s+addr (\w+)(?: p1 (\w+))?")
P_RE = re.compile(r"^P +\d+ \S+ \S+ \S+ ([0-9A-F]{64})")

label = None
packets = collections.defaultdict(list)
status_event = threading.Event()
state = {}
stop = False


def reader(ser, log, nbytes):
    buf = b""
    while not stop:
        buf += ser.read(4096)
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            line = raw.decode("utf-8", errors="replace").rstrip("\r")
            now = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
            log.write(f"{now} [{label or 'setup'}] {line}\n")
            m = STATUS_RE.search(line)
            if m:
                state.update(mode=m.group(1), ch=int(m.group(2)), rate=m.group(3), addr=m.group(4), addr2=m.group(5))
                status_event.set()
            m = P_RE.match(line)
            if m and label:
                packets[label].append(m.group(1)[: 2 * nbytes])


def send(ser, keys, timeout=2.0):
    status_event.clear()
    ser.write(keys.encode())
    if not status_event.wait(timeout):
        raise RuntimeError(f"scanner did not answer to {keys!r}")


def main():
    global label, stop
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--channel", type=int, default=50)
    ap.add_argument("--rate", default="1M")
    ap.add_argument("--addr", default="EBE85F75")
    ap.add_argument("--addr2", default="", help="optional second address (pipe 1), same length as --addr")
    ap.add_argument("--seconds", type=float, default=5.0, help="listening time per button")
    ap.add_argument("--nbytes", type=int, default=5, help="packet bytes to compare")
    ap.add_argument("--buttons", default=DEFAULT_BUTTONS, help="comma-separated labels, in order")
    args = ap.parse_args()
    buttons = [b.strip() for b in args.buttons.split(",") if b.strip()]

    logdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "logs")
    os.makedirs(logdir, exist_ok=True)
    logpath = os.path.join(logdir, datetime.datetime.now().strftime("label-%y%m%d-%H%M%S.log"))
    log = open(logpath, "w", buffering=1)

    ser = serial.Serial()
    ser.port, ser.baudrate, ser.timeout = args.port, 921600, 0.05
    ser.dtr = False
    ser.rts = False
    ser.open()
    ser.rts = True                                   # reset into a known state
    time.sleep(0.1)
    ser.rts = False
    t = threading.Thread(target=reader, args=(ser, log, args.nbytes), daemon=True)
    t.start()
    time.sleep(2.5)
    send(ser, f"@{args.addr};")
    if args.addr2:
        send(ser, f"&{args.addr2};")
    send(ser, f"{args.channel}c")
    for _ in range(3):
        if state.get("rate") == args.rate:
            break
        send(ser, "r")
    if (state.get("ch"), state.get("rate"), state.get("addr"), state.get("addr2") or "") != \
            (args.channel, args.rate, args.addr, args.addr2):
        raise RuntimeError(f"could not configure scanner, it reports {state}")

    print(f"Listening on ch{args.channel} ({2400 + args.channel} MHz), {args.rate}, address {args.addr}"
          + (f" + {args.addr2}" if args.addr2 else "") + ".")
    print(f"{len(buttons)} steps of {args.seconds:.0f} s. Log: {logpath}")
    print("For each step press the named button ONCE (short tap) unless it says 'hold'.\n")
    seen_by = collections.defaultdict(set)           # payload -> labels
    try:
        for i, b in enumerate(buttons, 1):
            name = f"{i:02d} {b}"
            input(f"[{i:2}/{len(buttons)}] Next: {b!r}. Press Enter, then the button... ")
            label = name
            end = time.time() + args.seconds
            while time.time() < end:
                print(f"\r    listening {end - time.time():4.1f} s  ({len(packets[name])} packets) ", end="", flush=True)
                time.sleep(0.1)
            label = None
            time.sleep(0.2)
            c = collections.Counter(packets[name])
            print("\r" + " " * 60 + "\r", end="")
            print("    " + ("  ".join(f"{p} x{n}" for p, n in c.most_common(4)) or "no packets"))
            for p in c:
                seen_by[p].add(name)
    finally:
        stop = True
        t.join(1)
        ser.close()
        log.close()
    print(f"\nLog: {logpath}")


if __name__ == "__main__":
    sys.exit(main())
