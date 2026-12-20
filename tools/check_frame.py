#!/usr/bin/env python3
"""All PC tests:
  1. builds the firmware's frame code (and txplan, txlimit) for the PC and compares every frame it
     prints with lumaro_frame.py (all three band constants K, several preamble lengths); the C++
     self tests (receive path, K, captured 51/77/95 frame, frequency list / subset / survey
     parsing, strict numbers, checksum, power cap) run in the same program; then the command test
     (firmware/nrf52840-transmitter/test/cmd_test.cpp: main.cpp with stubs: power cap, air-time
     cap and budget, overlong lines, the "send ... SEQ*XX" line, ver, SoftDevice refusal, firmware
     update) and the firmware update test (test/fwupdate_test.cpp: simulated flash, power cuts)
  2. the ESPHome header tests (firmware/esphome/test/lumaro_h_test.cpp, lumaro_rx_test.cpp, and
     tx_update_test.cpp: the ESP32's transmitter update against the transmitter's own update code),
     and that lumaro-bridge.yaml / nrf_image.h are what gen_yaml.py makes of it and of the UF2
  3. captured remote frames (tools/testdata/captured_frames.json, see capture_frames.py), plus a
     negative test: the same check with one constant for all bands must fail
  python3 tools/check_frame.py
"""
import os
import subprocess
import sys
import tempfile

import capture_frames
import lumaro_frame as ref

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.join(HERE, "..", "firmware", "nrf52840-transmitter")
# a frame our earlier ESP32 transmitter sent and the nRF24 decoded (built with the old single
# constant 0x9A, i.e. the 2472/2475 band K)
KNOWN = ("2EA5", 0xF8, (0x7A, 2, 0x14, 0x14), 0x9A, "0027AB0B292EA57A02141417F84EDE")


def cpp_frames():
    with tempfile.TemporaryDirectory() as d:
        exe = os.path.join(d, "host_test")
        src = [os.path.join(FW, "src", f) for f in ("lumaro_frame.cpp", "txplan.cpp", "txlimit.cpp", "fwupdate.cpp")]
        subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-o", exe,
                        os.path.join(FW, "test", "host_test.cpp"), *src], check=True)
        res = subprocess.run([exe], capture_output=True, text=True)
        cmd = os.path.join(d, "cmd_test")
        subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror",
                        "-I" + os.path.join(FW, "test", "stub"), "-I" + os.path.join(FW, "src"), "-o", cmd,
                        os.path.join(FW, "test", "cmd_test.cpp"), os.path.join(FW, "test", "stub", "hw_stub.cpp"),
                        *src], check=True)
        res_cmd = subprocess.run([cmd], capture_output=True, text=True)
        res.stderr += res_cmd.stderr
        res.returncode |= res_cmd.returncode
        fwu = os.path.join(d, "fwupdate_test")
        subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-o", fwu,
                        os.path.join(FW, "test", "fwupdate_test.cpp"), *src[2:]], check=True)
        res_fwu = subprocess.run([fwu], capture_output=True, text=True)
        res.stderr += res_fwu.stderr + res_fwu.stdout
        res.returncode |= res_fwu.returncode
        esp = os.path.join(d, "lumaro_h_test")
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-o", esp,
                        os.path.join(HERE, "..", "firmware", "esphome", "test", "lumaro_h_test.cpp")], check=True)
        res_esp = subprocess.run([esp], capture_output=True, text=True)
        rx = os.path.join(d, "lumaro_rx_test")
        esp_test = os.path.join(HERE, "..", "firmware", "esphome", "test")
        subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-o", rx,
                        os.path.join(esp_test, "lumaro_rx_test.cpp"), os.path.join(FW, "src", "lumaro_frame.cpp")],
                       check=True)
        res_rx = subprocess.run([rx], capture_output=True, text=True, cwd=esp_test)
        res_esp.stdout += res_rx.stdout
        res_esp.returncode |= res_rx.returncode
        upd = os.path.join(d, "tx_update_test")
        subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + os.path.join(FW, "src"),
                        "-I" + os.path.join(FW, "test"), "-o", upd, os.path.join(esp_test, "tx_update_test.cpp"),
                        *src[2:]], check=True)
        res_upd = subprocess.run([upd], capture_output=True, text=True)
        gen = subprocess.run([sys.executable, os.path.join(HERE, "..", "firmware", "esphome", "gen_yaml.py"), "--check"],
                             capture_output=True, text=True)
        res_esp.stdout += "\n" + res_upd.stdout + gen.stdout + gen.stderr
        res_esp.returncode |= res_upd.returncode | gen.returncode
    return res, res_esp


def main():
    res, res_esp = cpp_frames()
    print("== ESPHome headers (lumaro.h, lumaro_rx.h, tx_update.h) and generated files")
    print(res_esp.stdout.strip())
    print("== nRF52840 firmware code (C++ self tests)")
    print(res.stderr.strip())

    print("== C++ frames vs. Python reference")
    bad = 0
    lines = [l.split() for l in res.stdout.splitlines() if l.strip()]
    bands = set()
    for f in lines:
        idh, b12, seq, grp, b9, b10, k, pre, mac_cpp, chips_cpp = f
        mac = ref.build_mac(bytes.fromhex(idh), int(b12, 16), int(seq, 16), int(grp), int(b9, 16),
                            int(b10, 16), int(k, 16))
        want = (mac.hex().upper(), ref.chip_bytes(mac, int(pre)).hex().upper())
        bands.add(k)
        if (mac_cpp, chips_cpp) != want:
            bad += 1
            print(f"MISMATCH {f[:8]}:\n  C++ {mac_cpp} {chips_cpp}\n  ref {want}")
    idh, b12, c, k, mac_known = KNOWN
    if ref.build_mac(bytes.fromhex(idh), b12, *c, k).hex().upper() != mac_known:
        bad += 1
        print("MISMATCH with the known on-air frame")
    for mhz, b11 in ((2404, 0x51), (2445, 0x77), (2475, 0x95)):
        if ref.build_mac(bytes.fromhex("2EA5"), 0xF8, 0x60, 0, 0xC1, 0x01, ref.band_k(mhz))[11] != b11:
            bad += 1
            print(f"MISMATCH Python reference: captured frame {mhz} MHz byte 11 != {b11:02X}")
    print(f"{len(lines)} frames compared (K values {', '.join(sorted(bands))}; preamble 1/8/16/24), "
          f"known frame + captured 51/77/95 in Python: {'FAIL' if bad else 'all OK'}")

    print("== captured remote frames (tools/testdata/captured_frames.json)")
    cap_ok, _ = capture_frames.check()
    # negative test: with the old single constant for every band, the check has to fail
    orig = ref.band_k
    ref.band_k = lambda mhz: 0x9A
    try:
        neg_ok, _ = capture_frames.check(verbose=False)
    finally:
        ref.band_k = orig
    print(f"negative test (one constant 0x9A for all bands must be rejected): {'OK, rejected' if not neg_ok else 'FAIL, accepted'}")

    failed = bad or res.returncode or res_esp.returncode or not cap_ok or neg_ok
    print("\nRESULT:", "FAIL" if failed else "all tests passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
