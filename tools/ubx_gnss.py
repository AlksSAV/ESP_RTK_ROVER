"""Read CFG-GNSS from an F9P and report which signals are enabled.

Usage:
    python tools/ubx_gnss.py COM25

CFG-GNSS (0x06 0x3E) is a legacy message but still pollable on HPG 1.51 and
is the only readable view of the signal masks, because CFG-VALGET NAKs there.
"""
import sys
import time

import serial

SYNC = b"\xb5\x62"
CLS_CFG = 0x06

GNSS = {0: "GPS", 1: "SBAS", 2: "GAL", 3: "BDS", 4: "IMES", 5: "QZSS", 6: "GLO"}


def frame(cls, mid, payload=b""):
    body = bytes([cls, mid, len(payload) & 0xFF, len(payload) >> 8]) + payload
    a = b = 0
    for byte in body:
        a = (a + byte) & 0xFF
        b = (b + a) & 0xFF
    return SYNC + body + bytes([a, b])


def read_frames(ser, deadline):
    buf = bytearray()
    while time.time() < deadline:
        chunk = ser.read(256)
        if chunk:
            buf += chunk
        while True:
            start = buf.find(SYNC)
            if start < 0:
                del buf[: max(0, len(buf) - 1)]
                break
            del buf[:start]
            if len(buf) < 8:
                break
            length = buf[4] | (buf[5] << 8)
            total = 6 + length + 2
            if len(buf) < total:
                break
            body = bytes(buf[2 : 6 + length])
            a = b = 0
            for byte in body:
                a = (a + byte) & 0xFF
                b = (b + a) & 0xFF
            if a == buf[total - 2] and b == buf[total - 1]:
                yield body[0], body[1], body[4:]
            del buf[:total]


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "COM25"
    ser = serial.Serial(port, 115200, timeout=0.2)

    ser.reset_input_buffer()
    ser.write(frame(CLS_CFG, 0x3E))
    ser.flush()

    for c, i, p in read_frames(ser, time.time() + 2.0):
        if (c, i) != (CLS_CFG, 0x3E):
            continue
        num = p[3] if len(p) > 3 else 0
        print("CFG-GNSS: %d blocks" % num)
        print("  %-6s %-4s %-8s %-8s" % ("gnss", "sv", "enabled", "signals"))
        for n in range(num):
            off = 4 + n * 8
            if off + 8 > len(p):
                break
            gnss_id = p[off]
            sv_num = p[off + 1]
            flags = int.from_bytes(p[off + 4 : off + 8], "little")
            enabled = "yes" if flags & 1 else "NO"
            sig = []
            # bits 16..23 are the signal mask
            for bit in range(8):
                if flags & (1 << (16 + bit)):
                    sig.append(str(bit))
            print("  %-6s %-4d %-8s %s"
                  % (GNSS.get(gnss_id, gnss_id), sv_num, enabled,
                     ",".join(sig) if sig else "-"))
        ser.close()
        return

    print("no CFG-GNSS answer")
    ser.close()


if __name__ == "__main__":
    main()
