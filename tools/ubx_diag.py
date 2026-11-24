"""One-off diagnostics for a u-blox F9P: antenna status, signal masks, NAV-SAT.

Usage:
    python tools/ubx_diag.py COM25 [seconds]
"""
import sys
import time

import serial

SYNC = b"\xb5\x62"
CLS_ACK, ID_ACK = 0x05, 0x01
CLS_CFG, CLS_MON, CLS_NAV = 0x06, 0x0A, 0x01
CLS_SEC = 0x27

# CFG-VALGET: version 0, layer RAM, position 0, then keys.
KEY_SIGNAL_GPS_L1CA = 0x1031001F
KEY_SIGNAL_GPS_L2C = 0x10310021
KEY_SIGNAL_GAL_E1 = 0x10310003
KEY_SIGNAL_GAL_E5B = 0x10310004
KEY_SIGNAL_BDS_B1 = 0x10310007
KEY_SIGNAL_BDS_B2 = 0x10310008
KEY_SIGNAL_GLO_L1 = 0x1031000D
KEY_SIGNAL_GLO_L2 = 0x1031000E
KEY_SIGNAL_SBAS_ENA = 0x10310020
KEY_SIGNAL_QZSS_ENA = 0x10310002
KEY_HW_ANT_VOLTCTRL = 0x10A3002E
KEY_HW_ANT_SHORTDET = 0x10A3002F
KEY_HW_ANT_OPENDET = 0x10A30031
KEY_HW_ANT_PWRDOWN = 0x10A30033

SIGNALS = [
    ("GPS L1CA", KEY_SIGNAL_GPS_L1CA),
    ("GPS L2C", KEY_SIGNAL_GPS_L2C),
    ("GAL E1", KEY_SIGNAL_GAL_E1),
    ("GAL E5b", KEY_SIGNAL_GAL_E5B),
    ("BDS B1", KEY_SIGNAL_BDS_B1),
    ("BDS B2", KEY_SIGNAL_BDS_B2),
    ("GLO L1", KEY_SIGNAL_GLO_L1),
    ("GLO L2", KEY_SIGNAL_GLO_L2),
    ("SBAS", KEY_SIGNAL_SBAS_ENA),
    ("QZSS", KEY_SIGNAL_QZSS_ENA),
    ("ANT voltctrl", KEY_HW_ANT_VOLTCTRL),
    ("ANT shortdet", KEY_HW_ANT_SHORTDET),
    ("ANT opendet", KEY_HW_ANT_OPENDET),
    ("ANT pwrdown", KEY_HW_ANT_PWRDOWN),
]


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


def ask(ser, cls, mid, payload=b"", want=None, timeout=1.0):
    want = want or (cls, mid)
    ser.reset_input_buffer()
    ser.write(frame(cls, mid, payload))
    ser.flush()
    for c, i, p in read_frames(ser, time.time() + timeout):
        if (c, i) == want:
            return p
    return None


def valget(ser, keys):
    payload = bytes([0x00, 0x00, 0x00, 0x00])
    for key in keys:
        payload += key.to_bytes(4, "little")
    return ask(ser, CLS_CFG, 0x8B, payload, timeout=1.5)


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "COM25"
    seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 6.0
    ser = serial.Serial(port, 115200, timeout=0.2)

    print("CFG-VALGET (RAM)")
    resp = valget(ser, [k for _, k in SIGNALS])
    if resp is None:
        print("  NAK / no answer")
    else:
        for n, (name, _) in enumerate(SIGNALS):
            off = 4 + n
            if off < len(resp):
                print("  %-14s %d" % (name, resp[off]))

    print("\nMON-RF (antenna per band)")
    ser.write(frame(CLS_MON, 0x38))
    ser.flush()
    for c, i, p in read_frames(ser, time.time() + 1.5):
        if (c, i) == (CLS_MON, 0x38):
            blocks = p[1] if len(p) > 1 else 0
            for n in range(blocks):
                off = 4 + n * 24
                if off + 24 > len(p):
                    break
                status = p[off + 2]
                power = p[off + 3]
                noise = int.from_bytes(p[off + 12 : off + 14], "little")
                agc = int.from_bytes(p[off + 14 : off + 16], "little")
                cw = p[off + 16]
                print("  band %d: antStatus=%d power=%d noise=%d agc=%d cw=%d"
                      % (n, status, power, noise, agc, cw))
            print("  (antStatus 0 init, 1 unknown, 2 ok, 3 short, 4 open)")
            break
    else:
        print("  no MON-RF")

    print("\nNAV-STATUS")
    ser.write(frame(CLS_NAV, 0x03))
    ser.flush()
    for c, i, p in read_frames(ser, time.time() + 1.5):
        if (c, i) == (CLS_NAV, 0x03):
            print("  fixType=%d flags=0x%02x fixStat=0x%02x"
                  % (p[4], p[5], p[6]))
            break
    else:
        print("  no NAV-STATUS")

    print("\nNAV-SAT for %.0f s" % seconds)
    seen = False
    for c, i, p in read_frames(ser, time.time() + seconds):
        if (c, i) != (CLS_NAV, 0x35):
            continue
        seen = True
        num = p[5]
        cnr = []
        for n in range(num):
            off = 8 + n * 12
            if off + 12 > len(p):
                break
            cnr.append(p[off + 2])
        print("  numSV=%d  C/N0 max=%s" % (num, max(cnr) if cnr else "-"))
    if not seen:
        print("  no NAV-SAT frames (rate not enabled)")

    ser.close()


if __name__ == "__main__":
    main()
