#!/usr/bin/env python3
"""Builds the firmware's frame code for the PC and compares it with lumaro_frame.py.
Also checks one MAC against a frame that the ESP32 transmitter sent and the nRF24 decoded, and
runs the receive-path self test (sync position, decoding with chip errors, CRC rejection).
  python3 tools/check_frame.py
"""
import os
import subprocess
import sys
import tempfile

import lumaro_frame as ref

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.join(HERE, "..", "firmware", "nrf52840-transmitter")
REMOTES = [("2EA5", 0xF8), ("5F29", 0xF4), ("1234", 0xF8)]
CASES = [(0x7A, 2, 0x14, 0x14), (0x7A, 2, 0x14, 0x00), (0x00, 0, 0x01, 0x01),
         (0xFF, 4, 0xC5, 0x05), (0x41, 1, 0x09, 0x00)]
KNOWN = ("2EA5", 0xF8, (0x7A, 2, 0x14, 0x14), "0027AB0B292EA57A02141417F84EDE")


def main():
    with tempfile.TemporaryDirectory() as d:
        exe = os.path.join(d, "host_test")
        subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-o", exe,
                        os.path.join(FW, "test", "host_test.cpp"),
                        os.path.join(FW, "src", "lumaro_frame.cpp")], check=True)
        res = subprocess.run([exe], capture_output=True, text=True)
    print(res.stderr.strip())                      # receive-path self test
    lines = res.stdout.split()
    lines = list(zip(lines[0::2], lines[1::2]))
    bad = 0
    i = 0
    for idh, b12 in REMOTES:
        for c in CASES:
            mac = ref.build_mac(bytes.fromhex(idh), b12, *c)
            want = (mac.hex().upper(), ref.chip_bytes(mac).hex().upper())
            if lines[i] != want:
                bad += 1
                print(f"MISMATCH {idh} {c}:\n  C++ {lines[i]}\n  ref {want}")
            i += 1
    idh, b12, c, mac_known = KNOWN
    if ref.build_mac(bytes.fromhex(idh), b12, *c).hex().upper() != mac_known:
        bad += 1
        print("MISMATCH with the known on-air frame")
    print(f"{i} frames compared, known frame checked: {'FAIL' if bad else 'all OK'}")
    return 1 if bad or res.returncode else 0


if __name__ == "__main__":
    sys.exit(main())
