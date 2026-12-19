#!/usr/bin/env python3
"""Console for the LAMP TX firmware: send ON / OFF to the lamp via the ESP32-S3's Bluetooth radio.

Nothing is sent unless you type a command. The nRF24 listens on the same frequency and shows every
frame it hears: your real remote (remote 1) and our own transmissions ("echo").
Before each send the counter is set above the highest remote-1 counter seen (live or in the logs).

Commands:
  on / off          ON / OFF with no group (like the remote before a group button was pressed)
  on2 / off2        ON / OFF for group 2       (on1 ... on4, off1 ... off4 work the same way)
  g2on / g2off      the group buttons themselves (G2 ON = code 05, G2 OFF = code 14), also g1.. g4..
  code N G          any button code N (hex, e.g. 11 = +) with group byte G
  Every command = one "tap" like the real remote: ~100 ms frames type A (byte 10 = code), then
  ~400 ms type B (byte 10 = 00), same counter value.
  chan 0|18|33      BLE channel: 0 = 2404 MHz (default), 18 = 2442 MHz, 33 = 2472 MHz
  power 0-9         transmit power: -24 dBm + 3 dBm * n (default 8 = 0 dBm, max 9 = +3 dBm)
  events N          type-B advertising events per command, 20 ms apart (default 20)
  eventsa N         type-A events before them (default 5; 0 = only type B)
  seq               show the counter;  seq N  sets the next counter (decimal)
  quit

Usage:  ~/.local/share/uv/tools/platformio/bin/python lamp_console.py
"""
import glob
import os
import re
import sys
import threading
import time

import remote_id as r

BLE_TO_NRF = {0: 4, 18: 42, 33: 72}
NAMES = {v: k for k, v in r.BUILTIN.items()}


def latest_logged_seq():
    best = None
    for f in sorted(glob.glob(os.path.join(r.HERE, "logs", "*.log")), key=os.path.getmtime)[-15:]:
        for line in open(f, errors="replace"):
            m = r.PKT_RE.search(line)
            if m:
                p = r.parse_r(m.group(1), m.group(2))
                if p and p[0] == "remote 1":
                    best = p[1]
    return best


class Console:
    def __init__(self, sc):
        self.sc = sc
        self.max_seq = latest_logged_seq()
        self.sent = set()          # (seq, grp, code) we sent, to label echoes
        self.last_shown = None
        self.stop = False
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        while not self.stop:
            try:
                _, addr, payload = self.sc.packets.get(timeout=0.2)
            except r.queue.Empty:
                continue
            p = r.parse_r(addr, payload)
            if not p or p[0] != "remote 1":
                continue
            _, seq, grp, b9 = p
            key = (seq, grp, b9 & 0x3F)
            if key == self.last_shown:
                continue
            self.last_shown = key
            who = "echo (our TX)" if key in self.sent else "REAL REMOTE  "
            if key not in self.sent and (self.max_seq is None or 0 < (seq - self.max_seq) & 0xFF < 128):
                self.max_seq = seq                 # newer counter value (8-bit, wraps FF -> 00)
            name = r.BUILTIN.get(f"{b9 & 0x3F:02X}", "?")
            print(f"\r  heard: {who} seq {seq:02X}  group {grp}  {name}" + " " * 10 + "\n> ", end="", flush=True)

    def cmd(self, keys):
        self.sc.ser.write(keys.encode())
        time.sleep(0.15)

    def send(self, group, code):
        seq = ((self.max_seq if self.max_seq is not None else 0x60) + 1) & 0xFF
        self.cmd(f"{seq}q")
        self.sent.add((seq, group, code))
        self.max_seq = seq
        self.cmd(f"{group}g")
        self.cmd(f"{code}K")
        name = r.BUILTIN.get(f"{code:02X}", "?")
        print(f"  sent: {name} (code {code:02X}) group {group} seq {seq:02X}")


def main():
    logpath = os.path.join(r.HERE, "logs", time.strftime("console-%y%m%d-%H%M%S.log"))
    with open(logpath, "w", buffering=1) as log:
        sc = r.Scanner(r.DEFAULT_PORT, log)
        try:
            sc.setup(BLE_TO_NRF[0], a0=r.ANCH0, a1=r.ANCH1)   # nRF24: 2404 MHz, remote ID anchors
            for k in ("$2EA5F8;", "0w", "12k", "11P", "20e", "5E", "0m"):
                sc.ser.write(k.encode()); time.sleep(0.3)
            con = Console(sc)
            print(f"LAMP console. Remote-1 ID 2E A5, 2404 MHz, +9 dBm. Last remote-1 counter: "
                  f"{con.max_seq if con.max_seq is None else hex(con.max_seq)}. Log: {logpath}")
            print("Commands: on, off, on2, off2, g2on, g2off, code N G, chan 0|18|33, power N, events N, "
                  "eventsa N, seq [N], quit")
            while True:
                line = input("> ").strip().lower()
                if not line:
                    continue
                if line in ("quit", "exit", "q"):
                    break
                m = re.fullmatch(r"(on|off)([0-4]?)", line)
                if m:
                    con.send(int(m.group(2) or 0), 0x01 if m.group(1) == "on" else 0x09)
                    continue
                m = re.fullmatch(r"g([1-4])(on|off)", line)
                if m:
                    g = int(m.group(1))
                    con.send(g, int(NAMES[f"G{g} {m.group(2).upper()}"], 16))
                    continue
                m = re.fullmatch(r"code ([0-9a-f]{1,2}) ([0-4])", line)
                if m:
                    con.send(int(m.group(2)), int(m.group(1), 16))
                    continue
                m = re.fullmatch(r"eventsa (\d+)", line)
                if m and int(m.group(1)) <= 255:
                    con.cmd(f"{m.group(1)}E"); print(f"  {m.group(1)} type-A events per command"); continue
                m = re.fullmatch(r"chan (0|18|33)", line)
                if m:
                    ch = int(m.group(1))
                    con.cmd(f"{ch}w"); sc.send(f"{BLE_TO_NRF[ch]}c")
                    print(f"  BLE channel {ch}, nRF24 now listens on {2400 + BLE_TO_NRF[ch]} MHz")
                    continue
                m = re.fullmatch(r"power (\d+)", line)
                if m and int(m.group(1)) <= 9:
                    con.cmd(f"{m.group(1)}P"); print(f"  power {-24 + 3 * int(m.group(1))} dBm"); continue
                m = re.fullmatch(r"events (\d+)", line)
                if m and 1 <= int(m.group(1)) <= 255:
                    con.cmd(f"{m.group(1)}e"); print(f"  {m.group(1)} events per command"); continue
                m = re.fullmatch(r"seq(?: (\d+))?", line)
                if m:
                    if m.group(1):
                        con.max_seq = (int(m.group(1)) - 1) & 0xFF
                    print(f"  next counter: {((con.max_seq or 0x60) + 1) & 0xFF:02X}")
                    continue
                print("  unknown command")
        except (KeyboardInterrupt, EOFError):
            print()
        finally:
            sc.close()


if __name__ == "__main__":
    sys.exit(main())
