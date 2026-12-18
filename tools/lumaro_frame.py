#!/usr/bin/env python3
"""Python reference for the Lindby Lumaro remote frame (see docs/protocol.md).

Written independently of the C++ firmware code (string based), so the two can check each other.
  python3 lumaro_frame.py 2EA5 F8 7A 2 14 14     -> prints MAC and chip bytes
"""
import sys

WORD = 0xC0EF5CD9
HDR = bytes([0x00, 0x27, 0xAB, 0x0B, 0x29])
FLIPSET = set("2345ABCD")


def chips(nibble):
    """32 chips of a symbol as a '0'/'1' string in time order"""
    n = int(nibble, 16)
    k = (8 - (n & 7)) % 8
    w = f"{WORD:032b}"
    w = w[4 * k:] + w[:4 * k]                     # rotate left by 4k chips
    if n >= 8:
        w = "".join("1" if c == "0" else "0" for c in w)
    return w


def crc_kermit(data):
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    return crc


def build_mac(idb, b12, seq, group, b9, b10):
    m = HDR + bytes(idb) + bytes([seq, group, b9, b10])
    m += bytes([(sum(m) + 0x9A) & 0xFF, b12])
    crc = crc_kermit(m)
    return m + bytes([crc & 0xFF, crc >> 8])


def symbols(mac, pre=8):
    return "0" * pre + "7AF0" + "".join(f"{b & 15:X}{b >> 4:X}" for b in mac) + "0"


def chip_bytes(mac):
    sym = symbols(mac)
    out = ""
    for i, s in enumerate(sym):
        c = chips(s)
        if i + 1 < len(sym) and ((s in FLIPSET) != (sym[i + 1] in FLIPSET)):
            c = c[:-1] + ("1" if c[-1] == "0" else "0")
        out += c
    return bytes(int(out[i:i + 8], 2) for i in range(0, len(out), 8))


if __name__ == "__main__":
    idh, b12, seq, grp, b9, b10 = sys.argv[1:7]
    mac = build_mac(bytes.fromhex(idh), int(b12, 16), int(seq, 16), int(grp), int(b9, 16), int(b10, 16))
    print(mac.hex().upper(), chip_bytes(mac).hex().upper())
