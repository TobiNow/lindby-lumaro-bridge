#!/usr/bin/env python3
"""Send test: switch the lamp from the command line with the nRF52840 board (as remote 1).

Nothing is sent unless you type a send command. Each send is one button tap (~0.75 s on air,
6 frequencies, like the real remote).

  PY=~/.local/share/uv/tools/platformio/bin/python
  $PY tools/send_test.py              # interactive prompt
  $PY tools/send_test.py on           # one command, then exit (also: off, mainon, mainoff, ...)

Commands:
  on / off          button "G2 ON" / "G2 OFF"     (group buttons; other group: on 3, off 1, ...)
  mainon / mainoff  big "ON" / "OFF" button with group 2 selected   (mainon 3, ...)
  code XX [G]       any button code in hex (see docs/protocol.md), group G (default 2)
  hold XX MS [G]    hold button XX for MS ms (decimal, e.g. hold 11 2000 = "+" for 2 s; 3 counters)
  seq [XX]          show / set the next counter (hex)
  skip N            advance the counter by N (decimal), e.g. if the lamp ignores old counters
  status            board status
  !<text>           send <text> unchanged to the board (e.g. !power 4, !dump 05 2)
  quit

The counter (MAC byte 7) is unknown after presses of the real remote that nobody recorded. The tool
starts one above the highest counter it knows (logs of the real remote and of earlier send tests) and
counts up from there; it remembers the last one in tools/nrf24-scanner/logs/send_test_state.json.
Log: tools/nrf24-scanner/logs/send-<time>.log
"""
import argparse
import datetime
import glob
import json
import os
import re
import sys
import threading
import time

import serial

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bridge_console as bc      # noqa: E402  (latest_logged_seq, find_tx_port)

LOGDIR = os.path.join(HERE, "nrf24-scanner", "logs")
STATE = os.path.join(LOGDIR, "send_test_state.json")
SENT_RE = re.compile(r"^ok sent seq (\w\w) group (\d) code (\w\w)(?: id \w+ b12 \w+)?\s+A (\d+) rounds (\d+) "
                     r"frames (\d+) ms\s+B (\d+) rounds (\d+) frames (\d+) ms")
HELD_RE = re.compile(r"^ok held seq (\w\w)-(\w\w) group (\d) code (\w\w)")
G_ON = {1: 0x0C, 2: 0x05, 3: 0x06, 4: 0x07}
G_OFF = {1: 0x19, 2: 0x14, 3: 0x15, 4: 0x08}
NAMES = {0x01: "ON", 0x09: "OFF", **{v: f"G{g} ON" for g, v in G_ON.items()},
         **{v: f"G{g} OFF" for g, v in G_OFF.items()}}


def newer(a, b):
    """counter a is newer than b (8-bit, wraps)"""
    return b is None or 0 < (a - b) & 0xFF < 128


def load_state():
    try:
        return json.load(open(STATE)).get("last_sent")
    except (OSError, ValueError):
        return None


def save_state(seq):
    os.makedirs(LOGDIR, exist_ok=True)
    json.dump({"last_sent": seq, "time": datetime.datetime.now().isoformat(timespec="seconds")},
              open(STATE, "w"))


class Board:
    def __init__(self, port, log):
        self.ser = serial.Serial(port, 115200, timeout=0.1)
        self.log = log
        self.lines = []
        self.cv = threading.Condition()
        self.alive = True
        threading.Thread(target=self._reader, daemon=True).start()
        time.sleep(0.5)

    def _reader(self):
        buf = b""
        while self.alive:
            try:
                buf += self.ser.read(1024)
            except Exception:
                break
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode(errors="replace").strip()
                if line:
                    self.log.write(f"{datetime.datetime.now():%H:%M:%S.%f} [nrf52] {line}\n")
                    with self.cv:
                        self.lines.append(line)
                        self.cv.notify_all()

    def cmd(self, text, timeout=3.0):
        """send one command, return its answer line ('ok ...' / 'err ...') or None"""
        with self.cv:
            self.lines.clear()
        self.log.write(f"{datetime.datetime.now():%H:%M:%S.%f} [you] {text}\n")
        self.ser.write((text + "\n").encode())
        end = time.time() + timeout
        with self.cv:
            while time.time() < end:
                for l in self.lines:
                    if l.startswith(("ok", "err")):
                        return l
                self.cv.wait(0.1)
        return None

    def close(self):
        self.alive = False
        self.ser.close()


class Sender:
    def __init__(self, board):
        self.b = board
        known = bc.latest_logged_seq()
        last = load_state()
        start = known
        if last is not None and newer(last, start):
            start = last
        self.next = ((start if start is not None else 0x60) + 1) & 0xFF
        self.known, self.last = known, last

    def send(self, code, group):
        if self.b.cmd(f"seq {self.next:02X}") is None:
            print("  no answer from the board")
            return
        print(f"  sending {NAMES.get(code, f'code {code:02X}')} for group {group}, counter {self.next:02X} ...",
              flush=True)
        ans = self.b.cmd(f"send {code:02X} {group}", timeout=6.0)
        m = SENT_RE.match(ans or "")
        if not m:
            print(f"  board: {ans or 'no answer'}")
            return
        save_state(self.next)
        self.next = (self.next + 1) & 0xFF
        print(f"  sent: counter {m.group(1)}, group {m.group(2)}, code {m.group(3)}; "
              f"{int(m.group(5)) + int(m.group(8))} frames in {int(m.group(6)) + int(m.group(9))} ms "
              f"on 6 frequencies. Did the lamp react?")

    def hold(self, code, ms, group):
        if self.b.cmd(f"seq {self.next:02X}") is None:
            print("  no answer from the board")
            return
        print(f"  holding {NAMES.get(code, f'code {code:02X}')} for {ms} ms, group {group}, "
              f"counter from {self.next:02X} ...", flush=True)
        ans = self.b.cmd(f"hold {code:02X} {group} {ms}", timeout=ms / 1000 + 5)
        m = HELD_RE.match(ans or "")
        if not m:
            print(f"  board: {ans or 'no answer'}")
            return
        last = int(m.group(2), 16)
        save_state(last)
        self.next = (last + 1) & 0xFF
        print(f"  held: counters {m.group(1)}-{m.group(2)}. Did the lamp react?")

    def handle(self, line):
        """-> False to quit"""
        t = line.strip().split()
        if not t:
            return True
        c = t[0].lower()
        if c in ("quit", "exit", "q"):
            return False
        if c.startswith("!"):
            print("  board:", self.b.cmd(line.strip()[1:].strip()) or "no answer")
            return True
        try:
            g = int(t[1]) if len(t) > 1 and c in ("on", "off", "mainon", "mainoff") else 2
            if c in ("on", "off") and g not in G_ON:
                raise ValueError
            if not 0 <= g <= 4:
                raise ValueError
        except ValueError:
            print("  group: 1-4 (on/off), 0-4 (mainon/mainoff)")
            return True
        if c == "on":
            self.send(G_ON[g], g)
        elif c == "off":
            self.send(G_OFF[g], g)
        elif c == "mainon":
            self.send(0x01, g)
        elif c == "mainoff":
            self.send(0x09, g)
        elif c == "code" and len(t) >= 2:
            try:
                code = int(t[1], 16)
                grp = int(t[2]) if len(t) > 2 else 2
                assert 0 <= code <= 0xFF and 0 <= grp <= 4
            except (ValueError, AssertionError):
                print("  code XX [G]   (XX hex 00-FF, G 0-4)")
                return True
            self.send(code, grp)
        elif c == "hold" and len(t) >= 3:
            try:
                code, ms = int(t[1], 16), int(t[2])
                grp = int(t[3]) if len(t) > 3 else 2
                assert 0 <= code <= 0x3F and 100 <= ms <= 10000 and 0 <= grp <= 4
            except (ValueError, AssertionError):
                print("  hold XX MS [G]   (XX hex 00-3F, MS 100-10000, G 0-4)")
                return True
            self.hold(code, ms, grp)
        elif c == "seq":
            if len(t) > 1:
                try:
                    self.next = int(t[1], 16) & 0xFF
                except ValueError:
                    print("  seq XX (hex)")
                    return True
            print(f"  next counter: {self.next:02X}")
        elif c == "skip" and len(t) == 2 and t[1].isdigit():
            self.next = (self.next + int(t[1])) & 0xFF
            print(f"  next counter: {self.next:02X}")
        elif c == "status":
            print("  board:", self.b.cmd("status") or "no answer")
        elif c in ("help", "?"):
            print(__doc__.split("Commands:")[1].split("The counter")[0].rstrip())
        else:
            print("  unknown command (help)")
        return True


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="nRF52840 serial port (default: found automatically)")
    ap.add_argument("command", nargs="*", help="one command to run, e.g. on / off / mainon 2")
    args = ap.parse_args()
    port = args.port or bc.find_tx_port()
    if not port:
        sys.exit("nRF52840 board not found. Plug it in (USB) or give --port.")
    os.makedirs(LOGDIR, exist_ok=True)
    path = os.path.join(LOGDIR, f"send-{datetime.datetime.now():%y%m%d-%H%M%S}.log")
    with open(path, "w", buffering=1) as log:
        b = Board(port, log)
        try:
            st = None
            for _ in range(5):
                st = b.cmd("status", 2)
                if st:
                    break
            if not st or not st.startswith("ok status"):
                sys.exit("the board does not answer 'status' - is firmware/nrf52840-transmitter on it?")
            m = re.search(r"id (\w{4})", st)
            if not m or m.group(1) != "2EA5":
                sys.exit(f"the board is not set to remote 1 (2EA5): {st}")
            s = Sender(b)
            if not args.command:
                print(f"board: {port}\nlog:   {path}")
                print(f"Sending as remote 1 (ID 2EA5). Last known counter: real remote "
                      f"{'?' if s.known is None else f'{s.known:02X}'}, last send test "
                      f"{'-' if s.last is None else f'{s.last:02X}'} -> next {s.next:02X}.")
                print("Commands: on, off (G2 ON/OFF) | mainon, mainoff | code XX [G] | hold XX MS [G] | seq [XX] | skip N | "
                      "status | !<board cmd> | help | quit")
                while True:
                    try:
                        line = input("send> ")
                    except (EOFError, KeyboardInterrupt):
                        print()
                        break
                    if not s.handle(line):
                        break
            else:
                s.handle(" ".join(args.command))
        finally:
            b.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
