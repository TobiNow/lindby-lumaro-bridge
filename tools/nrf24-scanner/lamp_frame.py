#!/usr/bin/env python3
"""Reference implementation of the frame -> BLE AdvData conversion (must match src/lamp_tx.cpp).

  build_mac(id, b12, seq, group, b9, b10) -> 15 MAC bytes (checksum + CRC)
  adv_data(mac, pre, chan, offset)        -> pre-whitened BLE AdvData bytes
Whitening is implemented directly from the BLE spec (7-bit LFSR x^7 + x^4 + 1, position 0 = 1,
positions 1-6 = channel index MSB first, output from position 6), independently of the firmware's
(Grinberg-style) implementation.
"""
import remote_id as r
import walk_frame as w

HDR = bytes([0x00, 0x27, 0xAB, 0x0B, 0x29])


def build_mac(idb=b"\x2e\xa5", b12=0xF8, seq=0, group=0, b9=0x01, b10=0x01):
    m = bytearray(HDR + idb + bytes([seq, group, b9, b10]))
    m.append((sum(m) + 0x9A) & 0xFF)
    m.append(b12)
    crc = w.crc16(bytes(m), 0x8408, 0, True)
    m += bytes([crc & 0xFF, crc >> 8])
    return bytes(m)


def symbols(mac, pre=8):
    s = "0" * pre + "7AF0" + "".join(f"{b & 15:X}{b >> 4:X}" for b in mac) + "0"
    return s


def chip_bits(sym):
    """on-air bits in time order (list of 0/1); the last symbol's flip rule needs no successor"""
    h = r.onair_hex(sym)
    return [int(b) for b in bin(int(h, 16))[2:].zfill(len(h) * 4)]


def whitening_bits(chan, n):
    reg = [1] + [(chan >> (5 - i)) & 1 for i in range(6)]      # positions 0..6
    out = []
    for _ in range(n):
        o = reg[6]
        out.append(o)
        reg = [o] + reg[0:6]                                    # shift, feedback into position 0
        reg[4] ^= o                                             # x^4 tap
    return out


def adv_data(mac, pre=8, chan=0, offset=12):
    bits = chip_bits(symbols(mac, pre))
    wb = whitening_bits(chan, 8 * offset + len(bits))[8 * offset:]
    bits = [b ^ x for b, x in zip(bits, wb)]
    return bytes(sum(bits[8 * j + i] << i for i in range(8)) for j in range(len(bits) // 8))


if __name__ == "__main__":
    m = build_mac(seq=0x00, group=0)
    print("mac", m.hex().upper())
    print("adv", len(adv_data(m)), adv_data(m).hex().upper())
