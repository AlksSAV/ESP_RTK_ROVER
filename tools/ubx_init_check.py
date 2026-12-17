"""Replay the firmware's F9P boot sequence against a receiver on a PC port.

Usage:
    python tools/ubx_init_check.py COM25 [RATE]

Every message is exactly the one src/gnss_init_ubx.cpp sends, in the same
order, with the same payloads, and the ACK / NAK / silence of each is printed.
This is how the sequence is verified without wiring the receiver to the ESP32.

RATE is the NMEA rate in hertz - 1, 2, 5 or 10 - and defaults to 1. It sets
CFG-RATE and the CFG-MSG rate of GGA, GSA, RMC and VTG; GST and ZDA stay at
1 Hz, and GSV is asked for once every 5 seconds (5 * RATE epochs).

WARNING: this writes the receiver's configuration and saves it to flash, same
as a real boot does. It leaves the unit as a 115200-baud NMEA rover.
"""
import sys
import time

import serial

SYNC = b"\xb5\x62"
CLS_ACK, ID_ACK, ID_NAK = 0x05, 0x01, 0x00
CLS_CFG, CLS_MON = 0x06, 0x0A
ID_MON_VER = 0x04

GNSS_BAUD = 115200
DYNMODEL = 3
# Navigation rate in hertz; an optional command-line argument overrides it.
RATE_HZ = 1
WAIT = 0.4
PROBE = 0.6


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


def command(ser, cls, mid, payload=b"", wait=WAIT):
    ser.write(frame(cls, mid, payload))
    ser.flush()
    for c, i, p in read_frames(ser, time.time() + wait):
        if c != CLS_ACK or len(p) < 2:
            continue
        if p[0] != cls or p[1] != mid:
            continue
        return "ACK" if i == ID_ACK else "NAK"
    return "silent"


def ping(ser, wait=PROBE, verbose=False):
    ser.write(frame(CLS_MON, ID_MON_VER))
    ser.flush()
    for c, i, p in read_frames(ser, time.time() + wait):
        if (c, i) == (CLS_MON, ID_MON_VER):
            if verbose:
                print("    firmware: %s"
                      % p.split(b"\x00")[0].decode(errors="replace"))
            return True
    return False


def step(ser, name, cls, mid, payload=b"", wait=WAIT):
    result = command(ser, cls, mid, payload, wait)
    mark = "ok  " if result == "ACK" else "--  "
    print("  [%s] %-28s %s" % (mark, name, result))
    return result == "ACK"


def main():
    global RATE_HZ
    port = sys.argv[1] if len(sys.argv) > 1 else "COM25"
    if len(sys.argv) > 2:
        rate = int(sys.argv[2])
        if rate not in (1, 2, 5, 10):
            print("rate must be 1, 2, 5 or 10 Hz")
            return 1
        RATE_HZ = rate

    ser = None
    found = 0
    for baud in (GNSS_BAUD, 38400, 9600):
        ser = serial.Serial(port, baud, timeout=0.2)
        time.sleep(0.05)
        ser.reset_input_buffer()
        if ping(ser):
            found = baud
            break
        ser.close()
    if not found:
        sys.exit("no UBX answer at 115200/38400/9600")

    print("port %s, receiver answered at %d baud\n" % (port, found))
    print("step 1: probe (as firmware does)")
    print("  [ok  ] MON-VER                      answered")

    print("\nstep 2: CFG-PRT, UART1 -> %d baud" % GNSS_BAUD)
    prt = (bytes([1, 0]) + (0).to_bytes(2, "little")
           + (0x000008D0).to_bytes(4, "little")
           + GNSS_BAUD.to_bytes(4, "little")
           + (0x0001 | 0x0020).to_bytes(2, "little")   # in: UBX + RTCM3
           + (0x0001 | 0x0002).to_bytes(2, "little")   # out: UBX + NMEA
           + (0).to_bytes(2, "little")
           + (0).to_bytes(2, "little"))
    ser.write(frame(CLS_CFG, 0x00, prt))
    ser.flush()
    time.sleep(0.2)
    ser.reset_input_buffer()
    ser.baudrate = GNSS_BAUD
    time.sleep(0.1)
    ok = ping(ser)
    print("  [%s] UART1 at %d baud          %s"
          % ("ok  " if ok else "--  ", GNSS_BAUD, "answered" if ok else "silent"))

    print("\nstep 3: rover configuration")
    meas_ms = 1000 // RATE_HZ
    step(ser, "CFG-RATE %d Hz" % RATE_HZ, CLS_CFG, 0x08,
         bytes([meas_ms & 0xFF, (meas_ms >> 8) & 0xFF, 0x01, 0x00, 0x01, 0x00]))

    nav5 = bytearray(36)
    nav5[0] = 0x01
    nav5[2] = DYNMODEL
    step(ser, "CFG-NAV5 dynModel=%d" % DYNMODEL, CLS_CFG, 0x24, bytes(nav5))

    # CFG-MSG counts navigation epochs between outputs: 1 for every solution,
    # RATE_HZ for once per second, and 5 * RATE_HZ for once every five seconds.
    nmea = [("GGA", 0x00, 1), ("GSA", 0x02, 1),
            ("GSV", 0x03, 5 * RATE_HZ), ("RMC", 0x04, 1),
            ("VTG", 0x05, 1), ("GST", 0x07, RATE_HZ), ("ZDA", 0x08, RATE_HZ)]
    for name, mid, epochs in nmea:
        step(ser, "CFG-MSG %s / %d epochs" % (name, epochs), CLS_CFG, 0x01,
             bytes([0xF0, mid, 0, epochs, 0, 0, 0, 0]))
    step(ser, "CFG-MSG GLL off", CLS_CFG, 0x01,
         bytes([0xF0, 0x01, 0, 0, 0, 0, 0, 0]))

    tp5 = bytearray(32)
    tp5[0] = 0
    tp5[1] = 1
    tp5[8:12] = (1).to_bytes(4, "little")
    tp5[12:16] = (1).to_bytes(4, "little")
    tp5[16:20] = (100000).to_bytes(4, "little")
    tp5[20:24] = (100000).to_bytes(4, "little")
    tp5[28:32] = (0x3F).to_bytes(4, "little")
    step(ser, "CFG-TP5 1 PPS", CLS_CFG, 0x31, bytes(tp5))

    tmode3 = bytearray(20)
    a = step(ser, "CFG-TMODE3 (legacy)", CLS_CFG, 0x71, bytes(tmode3))
    if not a:
        step(ser, "CFG-VALSET TMODE-MODE=0", CLS_CFG, 0x8A,
             bytes([0, 0x07, 0, 0]) + (0x20030001).to_bytes(4, "little") + b"\x00")

    step(ser, "CFG-VALSET ANT-VOLTCTRL=1", CLS_CFG, 0x8A,
         bytes([0, 0x07, 0, 0]) + (0x10A3002E).to_bytes(4, "little") + b"\x01")

    cfg = bytearray(13)
    cfg[4:8] = (0xFFFF).to_bytes(4, "little")
    cfg[12] = 0x17
    a = step(ser, "CFG-CFG save (legacy)", CLS_CFG, 0x09, bytes(cfg), wait=1.0)
    if not a:
        step(ser, "CFG-VALSET save (flash)", CLS_CFG, 0x8A,
             bytes([0, 0x04, 0, 0]), wait=1.0)

    print("\nstep 4: verify")
    ser.reset_input_buffer()
    time.sleep(0.5)
    print("  [%s] MON-VER after save" % ("ok  " if ping(ser, 1.0, True) else "--  "))

    ser.write(frame(CLS_CFG, 0x00, bytes([1])))
    ser.flush()
    for c, i, p in read_frames(ser, time.time() + 1.5):
        if (c, i) == (CLS_CFG, 0x00) and len(p) >= 16:
            proto_in = int.from_bytes(p[12:14], "little")
            proto_out = int.from_bytes(p[14:16], "little")
            baud = int.from_bytes(p[8:12], "little")
            print("  [ok  ] UART1 %d baud, in 0x%04x, out 0x%04x"
                  % (baud, proto_in, proto_out))
            print("         expect in 0x0021 (UBX|RTCM3), out 0x0003 (UBX|NMEA)")
            break
    else:
        print("  [--  ] CFG-PRT poll: no answer")

    ser.close()


if __name__ == "__main__":
    main()
