"""Watch the NMEA stream a configured F9P produces, on a PC port.

Usage:
    python tools/ubx_nmea.py COM25 [seconds]

The firmware turns NMEA on for UART1, not USB, so a receiver wired to the PC
over USB is silent until GGA is also enabled on USB. This script enables it in
the RAM layer only (lost on power cycle, flash untouched), prints the sentences
and then turns USB output off again.

In a room with no sky the position fields are empty and the fix quality is 0 -
that is the expected answer, not a fault: it still proves the sentences are
being generated and the rate is right.
"""
import sys
import time

import serial

SYNC = b"\xb5\x62"
CLS_CFG = 0x06
CLS_ACK, ID_ACK = 0x05, 0x01

NMEA_IDS = {0x00: "GGA", 0x01: "GLL", 0x02: "GSA", 0x03: "GSV",
            0x04: "RMC", 0x05: "VTG", 0x06: "GRS", 0x07: "GST",
            0x08: "ZDA", 0x09: "GBS", 0x0A: "DTM", 0x0D: "GNS",
            0x0F: "VLW"}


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


def usb_rate(ser, msg_id, rate):
    # class F0, id, rateDDC, rateUART1, rateUART2, rateUSB, rateSPI, reserved
    payload = bytes([0xF0, msg_id, 0, 0, 0, rate, 0, 0])
    ser.write(frame(CLS_CFG, 0x01, payload))
    ser.flush()
    for c, i, p in read_frames(ser, time.time() + 0.8):
        if (c, i) == (CLS_ACK, ID_ACK):
            return True
    return False


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "COM25"
    seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 5.0

    ser = serial.Serial(port, 115200, timeout=0.2)

    wanted = [0x00, 0x02, 0x03, 0x04, 0x05, 0x07, 0x08]
    for mid in wanted:
        if not usb_rate(ser, mid, 1):
            print("  %s: rate not accepted" % NMEA_IDS[mid])
    print("NMEA on USB for %.0f s\n" % seconds)

    counts = {}
    sample = {}
    deadline = time.time() + seconds
    buf = b""
    while time.time() < deadline:
        buf += ser.read(512)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            line = line.strip(b"\r")
            if not line.startswith(b"$"):
                continue
            try:
                text = line.decode("ascii")
            except UnicodeDecodeError:
                continue
            tag = text[3:6]
            counts[tag] = counts.get(tag, 0) + 1
            sample.setdefault(tag, text)

    for tag in sorted(counts):
        print("  %-4s %3d  %s" % (tag, counts[tag], sample[tag][:78]))
    if not counts:
        print("  no NMEA - USB output not enabled or receiver silent")

    print("\nturning USB output back off")
    for mid in wanted:
        usb_rate(ser, mid, 0)
    ser.close()


if __name__ == "__main__":
    main()
