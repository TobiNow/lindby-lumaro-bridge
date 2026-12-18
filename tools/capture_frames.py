#!/usr/bin/env python3
"""Captured remote frames as test data for byte 11 (band rule), CRC and the counter.

The nRF24 receiver only sees 8 symbols per packet ("window"), so a frame is put together from
windows (see docs/research-log.md, 2026-12-18 review pass):
  complete   frames read with walk_frame.py (walks.json, all on 2475 MHz): all 15 bytes + CRC
  stitched   an ID window (bytes 7-9: counter, group, b9) and a group window (bytes 9-12: b9, b10,
             b11) of the same remote, group and b9 within 150 ms on the same channel
  taps       tx_pattern run (group-2 windows on all 6 frequencies): per tap the A frames (b10 =
             code) and B frames (b10 = 00) must give the same counter, and taps count up by one

  python3 tools/capture_frames.py extract   # logs -> tools/testdata/captured_frames.json
  python3 tools/capture_frames.py check     # check the JSON (also run by check_frame.py)

The window decoder here is written on top of lumaro_frame.py, independently of remote_id.py.
Logs of our own ESP32 BLE transmissions (console-, txtest-, txtail-, txwalk-, imgtest-) are skipped.
"""
import collections
import glob
import json
import os
import re
import sys

import lumaro_frame as lf

HERE = os.path.dirname(os.path.abspath(__file__))
SCANNER = os.path.join(HERE, "nrf24-scanner")
FIXTURE = os.path.join(HERE, "testdata", "captured_frames.json")
OWN_TX = ("console-", "txtest-", "txtail-", "txwalk-", "imgtest-")
PKT = re.compile(r"P +(\d+) ch(\d+) (\w+) ([0-9A-F]{10}) ([0-9A-F]{64})")
HEX = "0123456789ABCDEF"
IDS = {"2EA5": "F8", "5F29": "F4"}           # remote ID -> byte 12
B12_LO = {"8": "2EA5", "4": "5F29"}
MAX_ERR = 3
STITCH_MS = 150
TAP_GAP_MS = 300


# ---------------------------------------------------------------- window decoding
def _onair(nibbles):
    """chip string of a nibble sequence, with the symbol-boundary rule"""
    out = []
    for i, s in enumerate(nibbles):
        c = lf.chips(s)
        if i + 1 < len(nibbles) and ((s in lf.FLIPSET) != (nibbles[i + 1] in lf.FLIPSET)):
            c = c[:-1] + ("1" if c[-1] == "0" else "0")
        out.append(c)
    return "".join(out)


ANCHORS = {"%010X" % int(_onair(a + b)[:40], 2): (a, b) for a in HEX for b in HEX}
CHIPS = {n: int(lf.chips(n), 2) for n in HEX}


def decode(addr, payload):
    """8 nibbles after the anchor's first symbol ('?' = too noisy). The last chip of each symbol
    depends on the next symbol, so it is ignored."""
    bits = (int(addr[-2:], 16) << 256) | int(payload, 16)
    out = []
    for i in range(8):
        block = (bits >> (264 - 32 * (i + 1))) & 0xFFFFFFFF
        err, n = min((bin((block ^ c) & 0xFFFFFFFE).count("1"), n) for n, c in CHIPS.items())
        out.append(n if err <= MAX_ERR else "?")
    return "".join(out)


def _byte(lo, hi):
    return int(hi + lo, 16)


def windows(path):
    """(ms, mhz, kind, remote, a, b, c, d): kind 'id' -> seq, group, b9 / kind 'grp' -> group, b9, b10, b11"""
    for line in open(path, errors="replace"):
        m = PKT.search(line)
        if not m or m.group(3) != "1M" or m.group(4) not in ANCHORS:
            continue
        ms, mhz, addr, pl = int(m.group(1)), 2400 + int(m.group(2)), m.group(4), m.group(5)
        w = decode(addr, pl)
        if "?" in w:
            continue
        a = ANCHORS[addr]
        if a == ("2", "5") and w[:2] == "5A":                    # remote 1 ID: E 2 5 A
            yield ms, mhz, "id", "2EA5", _byte(w[2], w[3]), _byte(w[4], w[5]), _byte(w[6], w[7]), None
        elif a == ("5", "A") and w[0] == "A":
            yield ms, mhz, "id", "2EA5", _byte(w[1], w[2]), _byte(w[3], w[4]), _byte(w[5], w[6]), None
        elif a == ("5", "9") and w[:2] == "92":                  # remote 2 ID: F 5 9 2
            yield ms, mhz, "id", "5F29", _byte(w[2], w[3]), _byte(w[4], w[5]), _byte(w[6], w[7]), None
        elif a[1] == "0" and a[0] in "01234" and w[0] == "0" and w[7] in B12_LO:
            b9, b10, b11 = _byte(w[1], w[2]), _byte(w[3], w[4]), _byte(w[5], w[6])
            if 1 <= (b9 & 0x3F) <= 0x1F and b10 in (0, b9 & 0x3F):
                yield ms, mhz, "grp", B12_LO[w[7]], int(a[0]), b9, b10, b11


# ---------------------------------------------------------------- extraction
def extract():
    logs = sorted(glob.glob(os.path.join(SCANNER, "logs", "*.log")))
    if not logs:
        sys.exit("no logs in tools/nrf24-scanner/logs (they are not in git)")
    complete = []
    for w in json.load(open(os.path.join(SCANNER, "walks.json"))):
        if w.get("complete"):
            n = w["frame"][4:]                                   # after "7AF0", low nibble first
            mac = bytes(_byte(n[2 * i], n[2 * i + 1]) for i in range(15))
            complete.append({"label": w["label"], "mhz": 2475, "mac": mac.hex().upper()})
    stitched = []
    for path in logs:
        name = os.path.basename(path)
        if name.startswith(OWN_TX):
            continue
        ws = list(windows(path))
        ids = [w for w in ws if w[2] == "id"]
        seen = collections.Counter()
        for ms, mhz, _, rem, g, b9, b10, b11 in (w for w in ws if w[2] == "grp"):
            cand = {w[4] for w in ids if w[3] == rem and w[5] == g and w[6] == b9 and abs(w[0] - ms) <= STITCH_MS}
            if len(cand) == 1:
                seen[(rem, cand.pop(), g, b9, b10, b11, mhz)] += 1
        for (rem, seq, g, b9, b10, b11, mhz), n in sorted(seen.items(), key=lambda x: (x[0][6], x[0][1])):
            stitched.append({"log": name, "mhz": mhz, "remote": rem, "seq": seq, "group": g,
                             "b9": b9, "b10": b10, "b11": b11, "windows": n})
    taps = []
    tp = sorted(glob.glob(os.path.join(SCANNER, "logs", "txpattern-*.log")))
    for path in tp:
        cur = None
        for ms, mhz, kind, rem, g, b9, b10, b11 in sorted(windows(path)):
            if kind != "grp":
                continue
            if cur is None or ms - cur["end"] > TAP_GAP_MS or mhz != cur["mhz"]:
                cur = {"log": os.path.basename(path), "mhz": mhz, "remote": rem, "group": g, "end": ms,
                       "frames": collections.Counter()}
                taps.append(cur)
            cur["end"] = ms
            cur["frames"][(b9, b10, b11)] += 1
    taps = [{"log": t["log"], "mhz": t["mhz"], "remote": t["remote"], "group": t["group"],
             "frames": [{"b9": k[0], "b10": k[1], "b11": k[2], "n": n} for k, n in sorted(t["frames"].items())]}
            for t in taps]
    data = {"note": "generated by tools/capture_frames.py extract from the nRF24 logs; see its docstring",
            "complete": complete, "stitched": stitched, "taps": taps}
    os.makedirs(os.path.dirname(FIXTURE), exist_ok=True)
    with open(FIXTURE, "w") as f:
        json.dump(data, f, indent=1)
    print(f"wrote {FIXTURE}: {len(complete)} complete, {len(stitched)} stitched, {len(taps)} taps")


# ---------------------------------------------------------------- checks
def _hdr_sum(remote):
    return sum(lf.HDR) + sum(bytes.fromhex(remote))


def counter_of(remote, group, b9, b10, b11, mhz):
    """counter (byte 7) implied by byte 11 under the band rule"""
    return (b11 - _hdr_sum(remote) - group - b9 - b10 - lf.band_k(mhz)) & 0xFF


def check(path=FIXTURE, verbose=True):
    """returns (ok, summary lines)"""
    d = json.load(open(path))
    out, bad = [], 0
    # complete frames: byte 11 with the band K and CRC
    n_ok = 0
    for c in d["complete"]:
        mac = bytes.fromhex(c["mac"])
        rebuilt = lf.build_mac(mac[5:7], mac[12], mac[7], mac[8], mac[9], mac[10], lf.band_k(c["mhz"]))
        if rebuilt == mac:
            n_ok += 1
        else:
            bad += 1
            out.append(f"  MISMATCH complete {c['label']}: {c['mac']} rebuilt {rebuilt.hex().upper()}")
    out.append(f"complete frames: {n_ok}/{len(d['complete'])} rebuilt bit-exact (byte 11 band rule + CRC)")
    # stitched frames: K must be the channel's band K. A K of another band means the receiver heard
    # that band's signal (off-band channels like 2471/2477, rarely also on a band channel); counted
    # separately and only allowed as a small minority. Any other K is a failure.
    cnt = collections.Counter()
    band_ks = set(lf.BAND_K.values())
    for s in d["stitched"]:
        k = (s["b11"] - _hdr_sum(s["remote"]) - s["seq"] - s["group"] - s["b9"] - s["b10"]) & 0xFF
        if s["mhz"] in lf.BAND_K and k == lf.band_k(s["mhz"]):
            cnt["ok"] += 1
            cnt["ok %d" % s["mhz"]] += 1
        elif k in band_ks:
            cnt["cross"] += 1
            src = sorted(m for m, v in lf.BAND_K.items() if v == k)
            out.append(f"  cross-band: heard on {s['mhz']} MHz, K {k:02X} = band {src[0]}/{src[1]} "
                       f"({s['windows']} window{'s' if s['windows'] > 1 else ''}, {s['log']})")
        else:
            bad += 1
            out.append(f"  MISMATCH stitched (K {k:02X} is no band's K): {s}")
    if cnt["cross"] * 4 > cnt["ok"]:
        bad += 1
        out.append("  FAIL: too many cross-band frames")
    per_band = ", ".join(f"{m}: {cnt['ok %d' % m]}" for m in sorted(lf.BAND_K) if cnt["ok %d" % m])
    out.append(f"stitched frames: {cnt['ok']}/{len(d['stitched'])} match their channel's band K ({per_band}); "
               f"{cnt['cross']} cross-band receptions (K of another band), "
               f"{len(d['stitched']) - cnt['ok'] - cnt['cross']} with a K of no band")
    # taps: A and B frames give the same counter; counters per channel count up
    both = agree = 0
    seqs = []
    for t in d["taps"]:
        c = collections.Counter()
        kinds = collections.defaultdict(collections.Counter)
        for f in t["frames"]:
            s = counter_of(t["remote"], t["group"], f["b9"], f["b10"], f["b11"], t["mhz"])
            c[s] += f["n"]
            kinds["A" if f["b10"] else "B"][s] += f["n"]
        if kinds["A"] and kinds["B"]:
            both += 1
            agree += kinds["A"].most_common(1)[0][0] == kinds["B"].most_common(1)[0][0]
        seqs.append((t["mhz"], c.most_common(1)[0][0]))
    steps = collections.Counter(((b[1] - a[1]) & 0xFF) for a, b in zip(seqs, seqs[1:]))
    back = sum(n for s, n in steps.items() if s >= 128)
    if both != agree or back:
        bad += 1
    out.append(f"tx_pattern taps: {len(d['taps'])}; A/B frames give the same counter in {agree}/{both}; "
               f"counter never goes back: {'yes' if not back else 'NO (%d)' % back}; "
               f"range {seqs[0][1]:02X}..{seqs[-1][1]:02X}" if seqs else "tx_pattern taps: none")
    if verbose:
        print("\n".join(out))
    return bad == 0, out


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "check"
    if cmd == "extract":
        extract()
        return 0
    ok, _ = check()
    print("captured frames:", "all OK" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
