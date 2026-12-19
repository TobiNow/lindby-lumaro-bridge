#!/usr/bin/env python3
"""Guided capture run for the nRF24 scanner firmware (receive only).

Steps the scanner through channel x data rate x address combinations. For each combination
it asks you to PRESS (tap a remote button repeatedly) and then to STOP, and logs every line
the scanner prints, tagged with the combination and phase, to logs/capture-<time>.log.

Usage (with the PlatformIO Python, which has pyserial):
  ~/.local/share/uv/tools/platformio/bin/python capture_run.py
  ... --channels 42,6,75 --rates 250k,1M --addrs 00AA,0055 --press 5 --idle 3
  ... --addrs EBE85F75   (custom address, 2-5 bytes in on-air order)
  ... --addrs C0EF5CD9C0/3F10A3263F   (two custom addresses at once: pipe 0 / pipe 1, same length)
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
STATUS_RE = re.compile(r"# mode (\w+)\s+ch (\d+) .*rate (\w+)\s+addr (\w+)(?: p1 (\w+))?")

state = {"mode": None, "ch": None, "rate": None, "addr": None}
status_event = threading.Event()
phase = "setup"
counts = {}
stop = False


def reader(ser, log):
    buf = b""
    while not stop:
        buf += ser.read(4096)
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            line = raw.decode("utf-8", errors="replace").rstrip("\r")
            now = datetime.datetime.now().strftime("%H:%M:%S.%f")[:-3]
            log.write(f"{now} [{phase}] {line}\n")
            m = STATUS_RE.search(line)
            if m:
                state.update(mode=m.group(1), ch=int(m.group(2)), rate=m.group(3), addr=m.group(4),
                             addr2=m.group(5) or "")
                status_event.set()
            if line.startswith("P "):
                counts[phase] = counts.get(phase, 0) + 1


def send(ser, keys, timeout=2.0):
    status_event.clear()
    ser.write(keys.encode())
    if not status_event.wait(timeout):
        raise RuntimeError(f"scanner did not answer to {keys!r}")


STANDARD_ADDRS = ("00AA", "0055", "AAAAAA", "555555")


def set_combo(ser, ch, rate, spec):
    """spec: a standard address, a custom hex address, or 'HEX/HEX' (pipe 0 / pipe 1, same length)."""
    addr, _, addr2 = spec.partition("/")
    if addr not in STANDARD_ADDRS and (state["addr"] != addr or state.get("addr2", "") != addr2):
        send(ser, f"@{addr};")             # custom address (also switches to capture mode)
        if addr2:
            send(ser, f"&{addr2};")
    if state["mode"] != "CAPTURE":
        send(ser, "p")
    if state["ch"] != ch:
        send(ser, f"{ch}c")
    for _ in range(3):
        if state["rate"] == rate:
            break
        send(ser, "r")
    for _ in range(4):
        if state["addr"] == addr:
            break
        send(ser, "a")
    if (state["ch"], state["rate"], state["addr"], state.get("addr2", "")) != (ch, rate, addr, addr2):
        raise RuntimeError(f"could not set {ch} {rate} {spec}, scanner reports {state}")


def countdown(text, seconds):
    end = time.time() + seconds
    while True:
        left = end - time.time()
        if left <= 0:
            break
        print(f"\r    {text}  {left:4.1f} s ", end="", flush=True)
        time.sleep(0.1)
    print("\r" + " " * 70 + "\r", end="")


def main():
    global phase, stop
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=DEFAULT_PORT)
    ap.add_argument("--channels", default="42,6,75,2,48,79")
    ap.add_argument("--rates", default="250k,1M")
    ap.add_argument("--addrs", default="00AA,0055")
    ap.add_argument("--press", type=float, default=5.0, help="seconds of pressing per combination")
    ap.add_argument("--idle", type=float, default=3.0, help="seconds of silence per combination")
    ap.add_argument("--hold", action="store_true", help="ask to HOLD a button instead of tapping")
    args = ap.parse_args()

    combos = [(int(c), r, a) for c in args.channels.split(",")
              for r in args.rates.split(",") for a in args.addrs.split(",")]

    logdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "logs")
    os.makedirs(logdir, exist_ok=True)
    logpath = os.path.join(logdir, datetime.datetime.now().strftime("capture-%y%m%d-%H%M%S.log"))
    log = open(logpath, "w", buffering=1)

    ser = serial.Serial()
    ser.port, ser.baudrate, ser.timeout = args.port, 921600, 0.05
    ser.dtr = False
    ser.rts = False
    ser.open()
    ser.rts = True                 # reset the board into a known state
    time.sleep(0.1)
    ser.rts = False
    t = threading.Thread(target=reader, args=(ser, log), daemon=True)
    t.start()
    time.sleep(2.5)                # boot
    send(ser, "?")

    total = len(combos) * (args.press + args.idle)
    print(f"{len(combos)} combinations, about {total / 60:.1f} min. Log: {logpath}")
    action = "HOLD a button (e.g. G1 ON) down" if args.hold else "tap the ON button about twice per second"
    print(f"Hold the remote ~30-50 cm from the antenna. On PRESS: {action}.")
    print("On STOP: let go and don't touch anything.")
    countdown("starting in", 5)

    results = []
    try:
        for i, (ch, rate, addr) in enumerate(combos, 1):
            phase = "setup"
            set_combo(ser, ch, rate, addr)
            name = f"ch{ch} {rate} {addr.replace('/', '_')}"
            print(f"[{i:2}/{len(combos)}] {name}")
            phase = f"{name} STOP"
            countdown("STOP  - don't touch", args.idle)
            phase = f"{name} PRESS"
            countdown(">>> HOLD the button <<<" if args.hold else ">>> PRESS ON repeatedly <<<", args.press)
            phase = "setup"
            idle_n = counts.get(f"{name} STOP", 0)
            press_n = counts.get(f"{name} PRESS", 0)
            results.append((name, idle_n / args.idle, press_n / args.press))
            print(f"        packets/s  stop {idle_n / args.idle:6.1f}   press {press_n / args.press:6.1f}")
    finally:
        stop = True
        t.join(1)
        ser.close()
        log.close()

    print("\nSummary (packets per second, sorted by press - stop):")
    for name, idle_r, press_r in sorted(results, key=lambda r: r[1] - r[2]):
        print(f"  {name:18} stop {idle_r:6.1f}   press {press_r:6.1f}")
    print(f"\nLog: {logpath}")


if __name__ == "__main__":
    sys.exit(main())
