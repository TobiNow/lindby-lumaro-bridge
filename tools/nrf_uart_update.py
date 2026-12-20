#!/usr/bin/env python3
"""Update the nRF52840 transmitter firmware over its serial line ("fw" commands, see
firmware/nrf52840-transmitter/src/fwupdate.h). The same commands work on the board's USB serial and on
the UART to the ESP32; this tool uses a serial port, e.g. the board's USB port:

  python3 tools/nrf_uart_update.py /dev/serial/by-id/usb-Adafruit_Feather_nRF52840_Express_...-if00 \\
      tools/setup-gui/assets/transmitter.uf2
  python3 tools/nrf_uart_update.py --check tools/setup-gui/assets/transmitter.uf2     (only show the image)

Needs pyserial (pip install pyserial; PlatformIO's and ESPHome's Python have it). The board must already
run a firmware with the update commands (2.1.0 or later, "ver" ends in "fwupdate 1"); the first such
firmware goes on over USB (UF2 drive). Nothing is written to the application before the whole image
has arrived and been checked; an interrupted copy leaves the board in its UF2 bootloader (USB recovery).
"""
import argparse
import binascii
import struct
import sys
import time

APP_START = 0x26000
CHUNK = 64
UF2_FAMILY = 0xADA52840
MAGIC0, MAGIC1 = 0x58544D4C, 0x31474D49
INFO = struct.Struct("<II24s16siIII")      # fwupdate::ImageInfo


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def with_sum(line):
    x = 0
    for c in line.encode():
        x ^= c
    return "%s*%02X" % (line, x)


def load_image(path):
    data = open(path, "rb").read()
    if not path.lower().endswith(".uf2"):
        return data
    parts = {}
    for i in range(0, len(data) - 511, 512):
        b = data[i:i + 512]
        m0, m1, flags, addr, size, _, _, fam = struct.unpack("<8I", b[:32])
        if m0 != 0x0A324655 or m1 != 0x9E5D5157 or struct.unpack("<I", b[508:512])[0] != 0x0AB16F30:
            raise SystemExit("%s: not a UF2 file (block %d)" % (path, i // 512))
        if flags & 0x2000 and fam != UF2_FAMILY:
            raise SystemExit("%s: UF2 for another chip family (%08X)" % (path, fam))
        parts[addr] = b[32:32 + size]
    lo, hi = min(parts), max(a + len(d) for a, d in parts.items())
    if lo != APP_START:
        raise SystemExit("%s: starts at %05X, not at the application start %05X" % (path, lo, APP_START))
    img = bytearray(b"\xff" * (hi - lo))
    for a, d in parts.items():
        img[a - lo:a - lo + len(d)] = d
    return bytes(img)


def image_info(img):
    for o in range(0, len(img) - INFO.size + 1, 4):
        f = INFO.unpack_from(img, o)
        if f[0] == MAGIC0 and f[1] == MAGIC1 and f[7] == (~MAGIC0 & 0xFFFFFFFF):
            return {"board": f[2].split(b"\0")[0].decode(), "version": f[3].split(b"\0")[0].decode(),
                    "power_cap": f[4], "proto": f[5], "update": f[6]}
    return None


def next_offset(answer):
    """"ok fw data 80 next C0" -> 0xC0 (the board writes hex in upper case), None if malformed"""
    parts = answer.split()
    try:
        return int(parts[parts.index("next") + 1], 16)
    except (ValueError, IndexError):
        return None


class Link:
    def __init__(self, port):
        import serial  # noqa: PLC0415 (only needed for a real update)
        self.serial = serial
        self.port = port
        self.s = serial.Serial(port, 115200, timeout=0.1)
        time.sleep(0.3)
        self.s.reset_input_buffer()
        self.buf = b""

    def readline(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            if b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                return line.decode(errors="replace").strip()
            self.buf += self.s.read(max(1, self.s.in_waiting))   # returns as soon as anything arrived
        return None

    # sends a line, returns the first answer that starts with one of `want` (or "err"), None on timeout
    def ask(self, line, want, timeout=2.0):
        self.s.write((line + "\n").encode())
        end = time.time() + timeout
        while time.time() < end:
            r = self.readline(end - time.time())
            if r is None:
                break
            if r.startswith(want) or r.startswith("err"):
                return r
        return None

    def reopen(self, timeout=20):
        try:
            self.s.close()
        except OSError:
            pass
        end = time.time() + timeout
        while time.time() < end:
            time.sleep(1)
            try:
                self.s = self.serial.Serial(self.port, 115200, timeout=0.1)
                self.buf = b""
                return True
            except (OSError, self.serial.SerialException):
                continue
        return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", nargs="?", help="serial port of the transmitter (or of the line to it)")
    ap.add_argument("image", help="transmitter.uf2 or a .bin starting at 0x26000")
    ap.add_argument("--check", action="store_true", help="only read and show the image")
    ap.add_argument("--yes", action="store_true", help="do not ask before installing")
    a = ap.parse_args()

    img = load_image(a.image)
    info = image_info(img)
    crc = binascii.crc32(img) & 0xFFFFFFFF
    if not info:
        raise SystemExit("%s: no image descriptor - not an update-capable transmitter firmware" % a.image)
    print("image: %s, %d bytes, CRC-32 %08X, board %s, version %s, power cap %d dBm, UART protocol %d, "
          "update protocol %d" % (a.image, len(img), crc, info["board"], info["version"], info["power_cap"],
                                  info["proto"], info["update"]))
    if a.check:
        return
    if not a.port:
        raise SystemExit("give the serial port (or --check)")

    link = Link(a.port)
    ver = link.ask("ver", "ok ver", 3)
    print("board: %s" % ver)
    if not ver or "fwupdate" not in ver:
        raise SystemExit("the board does not answer with an update-capable firmware (needs 2.1.0 or later; "
                         "install that once over USB)")
    fi = link.ask("fw info", "ok fw info", 3)
    print("board: %s" % fi)
    if not fi or not fi.endswith(": ok"):
        raise SystemExit("the board cannot install an update now (see fw info above)")
    if " board %s " % info["board"] not in fi:
        raise SystemExit("the image is for board %s, the board says otherwise" % info["board"])
    if not a.yes and input("install version %s? [y/N] " % info["version"]).strip().lower() != "y":
        raise SystemExit("not installed")

    pages = (len(img) + 4095) // 4096
    r = link.ask(with_sum("fw begin %d %08x %s" % (len(img), crc, info["version"])), "ok fw begin",
                 2 + pages * 0.2)
    if not r or not r.startswith("ok"):
        raise SystemExit("fw begin: %s" % (r or "no answer"))
    print(r)
    t0 = time.time()
    retries = 0
    for off in range(0, len(img), CHUNK):
        d = img[off:off + CHUNK]
        line = with_sum("fw data %x %s %04x" % (off, d.hex(), crc16(d)))
        for attempt in range(5):
            r = link.ask(line, "ok fw data", 2)
            if r and r.startswith("ok fw data") and next_offset(r) == off + len(d):
                break
            retries += 1
            print("\nchunk %x: %s, again" % (off, r or "no answer"))
        else:
            link.ask("fw abort", "ok fw abort", 2)
            raise SystemExit("chunk %x failed 5 times; update aborted, the old firmware keeps running" % off)
        if off // CHUNK % 64 == 0 or off + len(d) >= len(img):
            print("\r%d of %d bytes" % (off + len(d), len(img)), end="", flush=True)
    print("\nsent in %.1f s (%d repeated chunks)" % (time.time() - t0, retries))
    r = link.ask(with_sum("fw end"), "ok fw verified", 5)
    print(r)
    if not r or not r.startswith("ok"):
        raise SystemExit("the image was not accepted; the old firmware keeps running")
    r = link.ask(with_sum("fw install"), "ok fw install", 3)
    print(r)
    if not r or not r.startswith("ok"):
        raise SystemExit("not installed; the old firmware keeps running")
    print("copying (about %.0f s), then the board restarts ..." % (pages * 0.1 + 1))
    time.sleep(pages * 0.1 + 2)
    if not link.reopen():
        raise SystemExit("the port did not come back; if the board shows its NICENANO drive, flash the UF2 there")
    time.sleep(3)                                    # the firmware waits up to 3 s for USB at start
    ver = link.ask("ver", "ok ver", 3)
    print("board: %s" % ver)
    if not ver or (" fw %s " % info["version"]) not in ver:
        raise SystemExit("the board does not report version %s" % info["version"])
    print("update to %s done" % info["version"])


if __name__ == "__main__":
    sys.exit(main())
