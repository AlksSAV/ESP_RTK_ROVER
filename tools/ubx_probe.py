"""Talk to a u-blox ZED-F9P over USB and report what it actually is.

Usage:
    python tools/ubx_probe.py COM7
    python tools/ubx_probe.py COM7 --baud 38400

Checks, in order:
  1. finds the port's baud (115200 / 38400 / 9600),
  2. UBX-MON-VER  - firmware and protocol version,
  3. UBX-CFG-PRT  - UART1 and USB settings: baud, in/out protocols,
  4. UBX-NAV-SAT  - satellites and C/N0, which proves the antenna is powered.

Everything is read-only except the NAV-SAT output rate, which is set in the
RAM layer only: it disappears on the next power cycle and never touches flash.

Needs pyserial (already in the PlatformIO penv).
"""
import sys
import time

import serial

SYNC = b"\xb5\x62"

CLS_ACK, ID_ACK, ID_NAK = 0x05, 0x01, 0x00
CLS_CFG, CLS_MON, CLS_NAV = 0x06, 0x0A, 0x01
ID_MON_VER, ID_CFG_PRT, ID_NAV_SAT = 0x04, 0x00, 0x35
ID_CFG_VALSET = 0x8A

# CFG-VALSET key: CFG-MSGOUT-UBX_NAV_SAT_USB (U1)
KEY_MSGOUT_NAV_SAT_USB = 0x20910018

PROTO = {0x0001: "UBX", 0x0002: "NMEA", 0x0004: "RTCM2", 0x0020: "RTCM3",
         0x0040: "SPARTN"}
PORTS = {0: "I2C", 1: "UART1", 2: "UART2", 3: "USB", 4: "SPI"}


def frame(cls, mid, payload=b""):
    body = bytes([cls, mid, len(payload) & 0xFF, len(payload) >> 8]) + payload
    a = b = 0
    for byte in body:
        a = (a + byte) & 0xFF
        b = (b + a) & 0xFF
    return SYNC + body + bytes([a, b])


def read_frames(ser, deadline):
    """Yield (cls, id, payload) for every complete, checksum-valid frame."""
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
    """Send a poll and return the first matching frame payload."""
    want = want or (cls, mid)
    ser.reset_input_buffer()
    ser.write(frame(cls, mid, payload))
    ser.flush()
    for c, i, p in read_frames(ser, time.time() + timeout):
        if (c, i) == want:
            return p
    return None


def find_baud(port):
    for baud in (115200, 38400, 9600):
        try:
            ser = serial.Serial(port, baud, timeout=0.2)
        except serial.SerialException as exc:
            sys.exit(f"cannot open {port}: {exc}")
        if ask(ser, CLS_MON, ID_MON_VER, timeout=0.6) is not None:
            return ser, baud
        ser.close()
    return None, None


def print_ver(payload):
    fields = payload.split(b"\x00")
    print("  software : %s" % fields[0].decode(errors="replace"))
    if len(fields) > 1:
        print("  hardware : %s" % fields[1].decode(errors="replace"))
    for ext in fields[2:]:
        if ext.startswith(b"PROTVER="):
            print("  protocol : %s" % ext.decode(errors="replace"))


def print_prt(payload):
    if len(payload) < 20:
        print("  (short CFG-PRT answer, %d bytes)" % len(payload))
        return
    port_id = payload[0]
    baud = int.from_bytes(payload[8:12], "little")
    in_proto = int.from_bytes(payload[12:14], "little")
    out_proto = int.from_bytes(payload[14:16], "little")

    def names(mask):
        return "|".join(n for bit, n in PROTO.items() if mask & bit) or "-"

    print("  %-6s %6d baud   in: %-14s out: %s"
          % (PORTS.get(port_id, port_id), baud, names(in_proto), names(out_proto)))


def enable_nav_sat(ser):
    """CFG-VALSET, layer RAM only: rate 1 for NAV-SAT on USB."""
    payload = bytes([0x00, 0x01, 0x00, 0x00]) + KEY_MSGOUT_NAV_SAT_USB.to_bytes(4, "little") + b"\x01"
    return ask(ser, CLS_CFG, ID_CFG_VALSET, payload,
               want=(CLS_ACK, ID_ACK), timeout=1.0) is not None


def print_sat(payload):
    if len(payload) < 8:
        return
    num = payload[5]
    print("  %d satellites" % num)
    rows = []
    for n in range(num):
        off = 8 + n * 12
        if off + 12 > len(payload):
            break
        gnss, svid, cno = payload[off], payload[off + 1], payload[off + 2]
        used = bool(payload[off + 11] & 0x08)
        rows.append((cno, gnss, svid, used))
    rows.sort(reverse=True)
    const = {0: "GPS", 1: "SBAS", 2: "GAL", 3: "BDS", 5: "QZSS", 6: "GLO"}
    for cno, gnss, svid, used in rows[:12]:
        print("    %-4s %3d  C/N0 %2d %s"
              % (const.get(gnss, gnss), svid, cno, "used" if used else ""))


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "COM7"

    ser, baud = find_baud(port)
    if ser is None:
        sys.exit("no UBX answer at 115200/38400/9600 - is this the F9P port?")

    print("port %s at %d baud\n" % (port, baud))

    print("MON-VER")
    ver = ask(ser, CLS_MON, ID_MON_VER)
    print_ver(ver) if ver else print("  no answer")

    print("\nCFG-PRT")
    for port_id in (1, 3):  # UART1, USB
        prt = ask(ser, CLS_CFG, ID_CFG_PRT, bytes([port_id]))
        print_prt(prt) if prt else print("  %s: no answer" % PORTS[port_id])

    print("\nNAV-SAT (3 s)")
    if enable_nav_sat(ser):
        for c, i, p in read_frames(ser, time.time() + 3.0):
            if (c, i) == (CLS_NAV, ID_NAV_SAT):
                print_sat(p)
                break
        else:
            print("  no NAV-SAT frame")
    else:
        print("  NAV-SAT rate could not be set (NAK)")

    ser.close()


if __name__ == "__main__":
    main()
