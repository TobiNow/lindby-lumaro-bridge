#!/usr/bin/env python3
"""Which device sends the packets? Listens on one channel with one address (default ch50, 1M,
EBE85F75) and runs timed phases: touch nothing / move the mouse / type / hold the remote.
Prints packets per phase. Log: logs/source-<time>.log

Usage: ~/.local/share/uv/tools/platformio/bin/python source_test.py [--channel 50] [--addr EBE85F75]
"""
import argparse
import datetime
import os
import re
import sys
import threading
import time

import serial

DEFAULT_PORT = "/dev/ttyACM0"   # or the stable name: ls /dev/serial/by-id/ (pass it with --port)
STATUS_RE = re.compile(r"# mode (\w+)\s+ch (\d+) .*rate (\w+)\s+addr (\w+)")
PHASES = [
    ("nothing", "Touch NOTHING - not the remote, not the mouse, not the keyboard"),
    ("mouse", "MOVE THE MOUSE continuously (don't touch the remote)"),
    ("nothing2", "Touch NOTHING again"),
    ("keyboard", "TYPE on the keyboard continuously, any keys (don't touch the remote)"),
    ("nothing3", "Touch NOTHING again"),
    ("remote", "HOLD a remote button (e.g. G1 ON), hands off mouse and keyboard"),
    ("nothing4", "Touch NOTHING again"),
]

phase = "setup"
counts = {}
state = {}
status_event = threading.Event()
stop = False


def reader(ser, log):
    buf = b""
    while not stop:
        buf += ser.read(4096)
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            line = raw.decode("utf-8", errors="replace").rstrip("\r")
            log.write(f"{datetime.datetime.now():%H:%M:%S.%f} [{phase}] {line}\n")
            m = STATUS_RE.search(line)
            if m:
                state.update(mode=m.group(1), ch=int(m.group(2)), rate=m.group(3), addr=m.group(4))
                status_event.set()
            if line.startswith("P "):
                counts[phase] = counts.get(phase, 0) + 1


def send(ser, keys):
    status_event.clear()
    ser.write(keys.encode())
    if not status_event.wait(2):
        raise RuntimeError(f"scanner did not answer to {keys!r}")


def main():
    global phase, stop
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--channel", type=int, default=50)
    ap.add_argument("--rate", default="1M")
    ap.add_argument("--addr", default="EBE85F75")
    ap.add_argument("--seconds", type=float, default=15)
    args = ap.parse_args()

    logdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "logs")
    os.makedirs(logdir, exist_ok=True)
    logpath = os.path.join(logdir, datetime.datetime.now().strftime("source-%y%m%d-%H%M%S.log"))
    log = open(logpath, "w", buffering=1)
    ser = serial.Serial()
    ser.port, ser.baudrate, ser.timeout = args.port, 921600, 0.05
    ser.dtr = False
    ser.rts = False
    ser.open()
    ser.rts = True
    time.sleep(0.1)
    ser.rts = False
    t = threading.Thread(target=reader, args=(ser, log), daemon=True)
    t.start()
    time.sleep(2.5)
    send(ser, f"@{args.addr};")
    send(ser, f"{args.channel}c")
    for _ in range(3):
        if state.get("rate") == args.rate:
            break
        send(ser, "r")
    if (state.get("ch"), state.get("rate"), state.get("addr")) != (args.channel, args.rate, args.addr):
        raise RuntimeError(f"could not configure scanner, it reports {state}")

    print(f"Listening on ch{args.channel} ({2400 + args.channel} MHz), {args.rate}, address {args.addr}.")
    print(f"{len(PHASES)} phases of {args.seconds:.0f} s, about {len(PHASES) * args.seconds / 60:.1f} min. "
          "Read each instruction; the next phase starts automatically.\n")
    for i in range(5, 0, -1):
        print(f"\r  first phase in {i} s - take your hands off everything ", end="", flush=True)
        time.sleep(1)
    print()
    try:
        for key, text in PHASES:
            phase = key
            end = time.time() + args.seconds
            while time.time() < end:
                print(f"\r  >>> {text}  [{end - time.time():4.1f} s, {counts.get(key, 0)} packets] ",
                      end="", flush=True)
                time.sleep(0.1)
            print(f"\r  {key:9} {counts.get(key, 0):4} packets  ({counts.get(key, 0) / args.seconds:.1f}/s)" + " " * 60)
    finally:
        phase = "end"
        stop = True
        t.join(1)
        ser.close()
        log.close()
    print(f"\nLog: {logpath}")


if __name__ == "__main__":
    sys.exit(main())
