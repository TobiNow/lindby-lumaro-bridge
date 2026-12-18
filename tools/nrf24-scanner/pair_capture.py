#!/usr/bin/env python3
"""Record what happens on air during pairing (receive only, scanner firmware).

Pairing per the manual: HOLD the group button and switch the lamp ON while holding.

Phases (prompted, choose with --phases):
  1 hold       : hold the group button ~6 s, lamp just stays on (normal long press, baseline)
  2 pair       : hold the group button, switch the lamp ON while holding, keep holding (= pairing)
  3 lamp-only  : switch the lamp off and on, do NOT touch the remote (does the lamp transmit?)
  4 pair-listen: pairing again, then release and keep still (does the lamp answer?)

Phases 1+2 listen with pipe 0 = the remote's ID anchor (bytes 7-9: seq, group, b9) and pipe 1 =
the anchor in byte 8 (bytes 9-12). Phases 3+4 listen with the generic "0 0" anchors (any frame in
this format, from any device); phase 3 rotates over channels 7/45/75.
All lines go to logs/pair-<time>.log; the analysis is done afterwards.

Usage:
  PY=~/.local/share/uv/tools/platformio/bin/python
  $PY pair_capture.py --remote "remote 2" --group 2 --phases 2,4
"""
import argparse
import datetime
import os
import sys
import time

import remote_id as r


def countdown(text, seconds):
    end = time.time() + seconds
    while (left := end - time.time()) > 0:
        print(f"\r    {text}  {left:4.1f} s ", end="", flush=True)
        time.sleep(0.1)
    print("\r" + " " * 70 + "\r", end="")


def count(sc):
    n = 0
    while not sc.packets.empty():
        sc.packets.get_nowait()
        n += 1
    return n


def pairing(sc, log, g, tag, after_s):
    input(f"Switch the lamp OFF. Press Enter, then: 1) press and HOLD [{g}], 2) switch the lamp ON "
          f"while holding, 3) keep holding until RELEASE. ")
    sc.flush()
    sc.tag = f"{tag} pair"
    countdown(f">>> HOLD [{g}], switch lamp ON, keep holding <<<", 12)
    sc.tag = f"{tag} after"
    print("    RELEASE now and keep still.")
    countdown("listening", after_s)
    print(f"    {count(sc)} packets")
    seen = input("    What did the lamp do (blink, flash, nothing ...)? ")
    log.write(f"# USER {tag} lamp reaction: {seen}\n")
    print()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=r.DEFAULT_PORT)
    ap.add_argument("--channel", type=int, default=75)
    ap.add_argument("--remote", default="remote 1", choices=list(r.REMOTES))
    ap.add_argument("--group", type=int, default=1, choices=[1, 2, 3, 4])
    ap.add_argument("--phases", default="1,2,3,4", help="which phases to run, e.g. 2,4")
    args = ap.parse_args()
    phases = {int(x) for x in args.phases.split(",")}

    ra = [a for a, (name, _) in r.ANCHORS.items() if name == args.remote][0]
    ga = r.anchor(str(args.group), "0")          # byte 8 = 0G -> nibbles G, 0
    g = f"G{args.group} ON"
    logpath = os.path.join(r.HERE, "logs", datetime.datetime.now().strftime("pair-%y%m%d-%H%M%S.log"))
    with open(logpath, "w", buffering=1) as log:
        sc = r.Scanner(args.port, log)
        try:
            sc.setup(args.channel, a0=ra, a1=ga)
            log.write(f"# remote {args.remote} group {args.group} phases {args.phases}\n")
            print(f"Scanner ready. {args.remote}, button [{g}]. Log: {logpath}\n")

            if 1 in phases:
                input(f"Phase 1 (normal long press): lamp stays on. Press Enter, then HOLD [{g}] until told. ")
                sc.flush(); sc.tag = "phase1 hold"
                countdown(f">>> HOLD [{g}] <<<", 6)
                sc.tag = "phase1 after"; print("    RELEASE."); countdown("wait", 2)
                print(f"    {count(sc)} packets\n")

            if 2 in phases:
                print("Phase 2 (pairing):")
                pairing(sc, log, g, "phase2", 3)

            if 3 in phases or 4 in phases:
                sc.send(f"@{r.ADDR0};"); sc.send(f"&{r.ADDR1};")

            if 3 in phases:
                input("Phase 3 (does the lamp transmit?): switch the lamp OFF, put the remote AWAY. "
                      "Press Enter, then switch the lamp ON and touch nothing. ")
                sc.flush()
                end = time.time() + 15
                i = 0
                while time.time() < end:
                    ch = [7, 45, 75][i % 3]; i += 1
                    sc.tag = f"phase3 lamp-only ch{ch}"
                    sc.send(f"{ch}c")
                    print(f"\r    listening ch{ch}  {end - time.time():4.1f} s ", end="", flush=True)
                    time.sleep(0.5)
                print(f"\r    {count(sc)} packets" + " " * 30 + "\n")
                sc.send(f"{args.channel}c")

            if 4 in phases:
                print("Phase 4 (pairing again, listening for an answer from the lamp):")
                pairing(sc, log, g, "phase4", 8)
        except KeyboardInterrupt:
            print()
        finally:
            sc.close()
    print(f"\nDone. Log: {logpath}")


if __name__ == "__main__":
    sys.exit(main())
