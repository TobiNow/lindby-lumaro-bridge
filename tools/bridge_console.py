#!/usr/bin/env python3
"""Test console: nRF52840 transmitter + nRF24 scanner as an independent "ear".

- Every line you type goes to the nRF52840 firmware (on 2, goff 2, send 14 2, status, rx off, ...).
  Nothing is sent unless you type a command.
- Before each sending command (on, off, gon, goff, send) the counter is set to one above the
  highest counter of the remote seen so far (nRF52840 receiver, nRF24, earlier logs).
- The nRF24 (ESP32-S3 scanner firmware) listens on one frequency and reports every frame of
  remote 1 / remote 2 it hears: "echo" = a frame we just sent, "REAL REMOTE" = the original.
- The nRF52840 also receives on its own (lines "rx ...") while it isn't sending.

Local commands (not sent to the nRF52840):
  listen MHz     nRF24 listening frequency (2404 2407 2442 2445 2472 2475; default 2404)
  autoseq on|off set the counter automatically before each send (default on)
  quit

Usage (from the repository root):
  PY=~/.local/share/uv/tools/platformio/bin/python
  $PY tools/bridge_console.py                       # ports found automatically
  $PY tools/bridge_console.py --tx-port /dev/ttyACM1 --no-nrf24
Log: tools/nrf24-scanner/logs/bridge-<time>.log
"""
import argparse
import glob
import os
import re
import sys
import threading
import time

import serial

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "nrf24-scanner"))
import remote_id as r            # noqa: E402
import tx_pattern                # noqa: E402  (seq_corrected: band rule for txpattern results)

SEND_RE = re.compile(r"^(on|off|gon|goff|send)\b")
RX_RE = re.compile(r"^rx id (\w{4}) seq (\w\w) group (\d) code (\w\w) b10 (\w\w) b12 (\w\w) rssi (-?\d+)")
SENT_RE = re.compile(r"^ok sent seq (\w\w) group (\d) code (\w\w)")
REMOTE_IDS = {v: k for k, v in r.REMOTES.items()}      # "2EA5" -> "remote 1"


def latest_logged_seq():
    """Last counter of remote 1 found in the logs (newest file wins): ID-anchor windows of the
    nRF24, 'rx' lines of the nRF52840, and the txpattern results (group-anchor windows; their
    counters come from byte 11, so the band rule is applied, also to files from before it)."""
    import json
    files = glob.glob(os.path.join(r.HERE, "logs", "*.log")) + \
        glob.glob(os.path.join(r.HERE, "logs", "txpattern-*.json"))
    last = None
    for f in sorted(files, key=os.path.getmtime)[-25:]:
        found = None
        if f.endswith(".json"):
            try:
                d = json.load(open(f))
                for mhz, ch in d.get("channels", {}).items():
                    for t in ch.get("taps", []):
                        s = tx_pattern.seq_corrected(d, mhz, t["seq"])
                        found = s if found is None or 0 < (s - found) & 0xFF < 128 else found
            except (ValueError, KeyError):
                pass
        else:
            for line in open(f, errors="replace"):
                m = r.PKT_RE.search(line)
                if m:
                    p = r.parse_r(m.group(1), m.group(2))
                    if p and p[0] == "remote 1":
                        found = p[1]
                    continue
                m = RX_RE.search(line.split("[nrf52] ", 1)[-1])
                if m and m.group(1) == r.REMOTES["remote 1"]:
                    found = int(m.group(2), 16)
        if found is not None:
            last = found
    return last


def find_tx_port():
    ports = [p for p in glob.glob("/dev/serial/by-id/*") if "1a86" not in p]   # 1a86 = scanner board
    for key in ("nRF52", "Adafruit", "nice", "Feather", "SuperMini", "Pro_Micro"):
        hits = [p for p in ports if key.lower() in p.lower()]
        if hits:
            return hits[0]
    return ports[0] if len(ports) == 1 else None


def code_name(code):
    return r.BUILTIN.get(f"{code & 0x3F:02X}", "?")


class Bridge:
    def __init__(self, port, log, sc):
        self.log = log
        self.sc = sc
        self.lock = threading.Lock()
        self.max_seq = latest_logged_seq()
        self.sent = set()                     # (seq, group, code & 0x3F) we sent
        self.last_echo = None
        self.autoseq = True
        self.stop = False
        self.ser = serial.Serial(port, 115200, timeout=0.1)
        self.answer = threading.Event()
        threading.Thread(target=self.tx_reader, daemon=True).start()
        if sc:
            threading.Thread(target=self.nrf24_reader, daemon=True).start()

    def out(self, text):
        with self.lock:
            print(f"\r{text}" + " " * 8 + "\n> ", end="", flush=True)

    def newer(self, seq):
        if self.max_seq is None or 0 < (seq - self.max_seq) & 0xFF < 128:
            self.max_seq = seq

    # ---- nRF52840 --------------------------------------------------------------------------
    def tx_reader(self):
        buf = b""
        while not self.stop:
            buf += self.ser.read(512)
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode(errors="replace").strip()
                if not line:
                    continue
                self.log.write(f"{time.strftime('%H:%M:%S')} [nrf52] {line}\n")
                m = RX_RE.match(line)
                if m:
                    idh, seq, grp, code = m.group(1), int(m.group(2), 16), int(m.group(3)), int(m.group(4), 16)
                    who = REMOTE_IDS.get(idh, f"ID {idh}")
                    if idh == r.REMOTES["remote 1"] and (seq, grp, code & 0x3F) not in self.sent:
                        self.newer(seq)
                    self.out(f"  nRF52840 heard: {who}  seq {seq:02X}  group {grp}  {code_name(code)}"
                             f"  (code {code:02X}, b10 {m.group(5)}, rssi {m.group(7)} dBm)")
                    continue
                m = SENT_RE.match(line)
                if m:
                    self.sent.add((int(m.group(1), 16), int(m.group(2)), int(m.group(3), 16) & 0x3F))
                if line.startswith(("ok", "err")):
                    self.answer.set()
                self.out(f"  {line}")

    def tx(self, line, wait=2.0):
        self.answer.clear()
        self.log.write(f"{time.strftime('%H:%M:%S')} [you] {line}\n")
        self.ser.write((line + "\n").encode())
        return self.answer.wait(wait)

    def send_cmd(self, line):
        if self.autoseq:
            seq = ((self.max_seq if self.max_seq is not None else 0x60) + 1) & 0xFF
            self.tx(f"seq {seq:02X}")
            self.max_seq = seq
        if not self.tx(line, wait=5.0):
            self.out("  (no answer from the nRF52840)")

    # ---- nRF24 -------------------------------------------------------------------------------
    def nrf24_reader(self):
        while not self.stop:
            try:
                _, addr, payload = self.sc.packets.get(timeout=0.2)
            except r.queue.Empty:
                continue
            p = r.parse_r(addr, payload)
            if not p:
                continue
            remote, seq, grp, b9 = p
            key = (remote, seq, grp, b9 & 0x3F)
            if key == self.last_echo:
                continue
            self.last_echo = key
            ours = remote == "remote 1" and (seq, grp, b9 & 0x3F) in self.sent
            if remote == "remote 1" and not ours:
                self.newer(seq)
            who = "echo (our TX)" if ours else f"REAL {remote.upper()}"
            self.out(f"  nRF24 heard: {who}  seq {seq:02X}  group {grp}  {code_name(b9)}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tx-port", help="nRF52840 serial port (default: found automatically)")
    ap.add_argument("--nrf24-port", default=r.DEFAULT_PORT)
    ap.add_argument("--no-nrf24", action="store_true", help="without the nRF24 scanner")
    ap.add_argument("--listen", type=int, default=2404, help="nRF24 frequency in MHz")
    args = ap.parse_args()

    port = args.tx_port or find_tx_port()
    if not port:
        print("nRF52840 not found. Plug it in, check `ls /dev/serial/by-id/`, then use --tx-port.")
        return 1
    logpath = os.path.join(r.HERE, "logs", time.strftime("bridge-%y%m%d-%H%M%S.log"))
    os.makedirs(os.path.dirname(logpath), exist_ok=True)
    with open(logpath, "w", buffering=1) as log:
        sc = None
        if not args.no_nrf24:
            sc = r.Scanner(args.nrf24_port, log)
            sc.setup(args.listen - 2400, a0=r.ANCH0, a1=r.ANCH1)
        b = Bridge(port, log, sc)
        try:
            print(f"nRF52840: {port}")
            print(f"nRF24: {'off' if not sc else f'listening on {args.listen} MHz'}.  "
                  f"Last remote-1 counter: {'?' if b.max_seq is None else f'{b.max_seq:02X}'}.  Log: {logpath}")
            if not b.tx("status"):
                print("  (no answer to 'status' - is the transmitter firmware on the board?)")
            while True:
                line = input("> ").strip()
                low = line.lower()
                if not line:
                    continue
                if low in ("quit", "exit", "q"):
                    break
                m = re.fullmatch(r"listen (\d{4})", low)
                if m:
                    if not sc:
                        print("  nRF24 not in use"); continue
                    mhz = int(m.group(1))
                    sc.send(f"{mhz - 2400}c")
                    print(f"  nRF24 listens on {mhz} MHz")
                    continue
                m = re.fullmatch(r"autoseq (on|off)", low)
                if m:
                    b.autoseq = m.group(1) == "on"
                    print(f"  autoseq {m.group(1)}")
                    continue
                if SEND_RE.match(low):
                    b.send_cmd(line)
                else:
                    b.tx(line)
                    time.sleep(0.1)
        except (KeyboardInterrupt, EOFError):
            print()
        finally:
            b.stop = True
            b.ser.close()
            if sc:
                sc.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
