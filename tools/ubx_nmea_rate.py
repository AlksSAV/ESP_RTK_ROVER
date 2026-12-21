"""Measure the NMEA sentence intervals a u-blox receiver emits on UART1.

Usage:
    python tools/ubx_nmea_rate.py COM25 [RATE ...]

RATE is one or more navigation rates in hertz - 1, 2, 5 or 10 - and defaults
to 2 5 10. For each rate the receiver is configured exactly as the firmware
configures it: GGA/GSA/RMC/VTG once per navigation epoch, GST/ZDA once per
second, GSV once every five seconds, GLL off. The sentences that arrive on
UART1 are timestamped and the measured interval and frequency are printed per
sentence type.

Both receiver generations are handled the way the firmware does it: classic
CFG-RATE/CFG-MSG on the F9P (HPG 1.x) and CFG-VALSET keys on the X20P
(HPG 2.x), picked by probing, not by the version string.

UART1 is set to 115200 baud with UBX+RTCM3 in and UBX+NMEA out. Configuration
is applied to RAM only: nothing is saved to flash, so a power cycle restores
the receiver's previous state. It does leave UART1 at 115200 and emitting
NMEA at the last tested rate until reset.
"""
import sys
import time

import serial

SYNC = b"\xb5\x62"
CLS_ACK, ID_ACK, ID_NAK = 0x05, 0x01, 0x00
CLS_CFG, CLS_MON = 0x06, 0x0A
ID_MON_VER = 0x04

GNSS_BAUD = 115200
WAIT = 0.5
PROBE = 0.5
WINDOW_S = 12.0

# NMEA ids used by the firmware (class 0xF0). GLL is turned off.
GGA, GLL, GSA, GSV, RMC, VTG, GST, ZDA = 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x07, 0x08

# CFG-VALSET keys for HPG 2.x (ZED-X20P), same set as src/gnss_init_ubx.cpp.
K_UART1_BAUDRATE = 0x40520001
K_UART1IN_UBX = 0x10730001
K_UART1IN_RTCM3X = 0x10730004
K_UART1OUT_UBX = 0x10740001
K_UART1OUT_NMEA = 0x10740002
K_RATE_MEAS = 0x30210001
K_RATE_NAV = 0x30210002
K_RATE_TIMEREF = 0x20210003

# CFG-MSGOUT NMEA on UART1 (6.9.10), with the rate kind the firmware asks for.
NMEA_KEYS = [
    ("GGA", 0x209100BB, "follow"),
    ("GSA", 0x209100C0, "follow"),
    ("GSV", 0x209100C5, "gsv"),
    ("RMC", 0x209100AC, "follow"),
    ("VTG", 0x209100B1, "follow"),
    ("GST", 0x209100D4, "1hz"),
    ("ZDA", 0x209100D9, "1hz"),
    ("GLL", 0x209100CA, "off"),
]

NMEA_ORDER = ["GGA", "GSA", "GSV", "RMC", "VTG", "GST", "ZDA", "GLL"]
FOLLOW = {"GGA", "GSA", "RMC", "VTG"}
ONCE = {"GST", "ZDA"}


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


def ping(ser, wait=PROBE):
    ser.write(frame(CLS_MON, ID_MON_VER))
    ser.flush()
    for c, i, p in read_frames(ser, time.time() + wait):
        if (c, i) == (CLS_MON, ID_MON_VER):
            return p.split(b"\x00")[0].decode(errors="replace")
    return None


def key_size(key):
    # Value width is encoded in the key itself (bits 30..28), as in the firmware.
    return {0x1: 1, 0x2: 1, 0x3: 2, 0x4: 4, 0x5: 8}[(key >> 28) & 0x7]


def valset_payload(layers, pairs):
    out = bytearray([0x00, layers, 0x00, 0x00])
    for key, value in pairs:
        out += key.to_bytes(4, "little")
        out += int(value).to_bytes(key_size(key), "little")
    return bytes(out)


def set_uart1(ser, legacy):
    """Move UART1 to 115200 with UBX+RTCM3 in and UBX+NMEA out."""
    if legacy:
        prt = (bytes([1, 0]) + (0).to_bytes(2, "little")
               + (0x000008D0).to_bytes(4, "little")
               + GNSS_BAUD.to_bytes(4, "little")
               + (0x0001 | 0x0020).to_bytes(2, "little")
               + (0x0001 | 0x0002).to_bytes(2, "little")
               + (0).to_bytes(2, "little")
               + (0).to_bytes(2, "little"))
        ser.write(frame(CLS_CFG, 0x00, prt))
    else:
        kv = [
            (K_UART1_BAUDRATE, GNSS_BAUD),
            (K_UART1IN_UBX, 1),
            (K_UART1IN_RTCM3X, 1),
            (K_UART1OUT_UBX, 1),
            (K_UART1OUT_NMEA, 1),
        ]
        ser.write(frame(CLS_CFG, 0x8A, valset_payload(0x01, kv)))
    ser.flush()
    time.sleep(0.2)
    ser.reset_input_buffer()
    ser.baudrate = GNSS_BAUD
    time.sleep(0.1)
    return ping(ser) is not None


def configure(ser, legacy, rate):
    """Apply the firmware's NMEA split for this navigation rate (RAM only)."""
    ok = True
    if legacy:
        meas_ms = 1000 // rate
        if command(ser, CLS_CFG, 0x08,
                   bytes([meas_ms & 0xFF, meas_ms >> 8, 0x01, 0x00,
                          0x01, 0x00])) != "ACK":
            ok = False
        msgs = [
            (GGA, 1), (GSA, 1), (GSV, 5 * rate), (RMC, 1),
            (VTG, 1), (GST, rate), (ZDA, rate), (GLL, 0),
        ]
        for mid, epochs in msgs:
            if command(ser, CLS_CFG, 0x01,
                       bytes([0xF0, mid, 0, epochs, 0, 0, 0, 0])) != "ACK":
                ok = False
        return ok

    if command(ser, CLS_CFG, 0x8A, valset_payload(0x01, [
            (K_RATE_MEAS, 1000 // rate),
            (K_RATE_NAV, 1),
            (K_RATE_TIMEREF, 1)])) != "ACK":
        ok = False
    kv = []
    for _name, key, kind in NMEA_KEYS:
        if kind == "follow":
            value = 1
        elif kind == "gsv":
            value = 5 * rate
        elif kind == "1hz":
            value = rate
        else:
            value = 0
        kv.append((key, value))
    if command(ser, CLS_CFG, 0x8A, valset_payload(0x01, kv)) != "ACK":
        ok = False
    return ok


def parse_nmea(raw):
    """Return the body of a checksum-valid NMEA sentence, or None."""
    if not raw.startswith(b"$"):
        return None
    star = raw.rfind(b"*")
    if star < 2 or len(raw) != star + 3:
        return None
    body = raw[1:star]
    try:
        want = int(raw[star + 1 : star + 3], 16)
    except ValueError:
        return None
    cs = 0
    for byte in body:
        cs ^= byte
    if cs != want:
        return None
    try:
        return body.decode("ascii")
    except UnicodeDecodeError:
        return None


def extract_nmea(buf):
    """Pull complete valid NMEA sentences out of a mixed UART byte stream."""
    out = []
    while True:
        start = buf.find(b"$")
        if start < 0:
            buf.clear()
            return out
        if start:
            del buf[:start]
        # NMEA 0183 sentences are at most 82 characters including $ and CRLF.
        limit = min(len(buf), 120)
        nl = buf.find(b"\n", 0, limit)
        if nl < 0:
            if len(buf) >= limit:
                del buf[:1]  # not a sentence - look for the next '$'
                continue
            return out  # incomplete, wait for more bytes
        raw = bytes(buf[:nl]).strip(b"\r")
        text = parse_nmea(raw)
        if text is not None:
            out.append(text)
            del buf[: nl + 1]
        else:
            del buf[:1]


def measure(ser, seconds):
    """Collect timestamps per sentence type (GSV: first sentence of a cycle)."""
    samples = {}
    buf = bytearray()
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        chunk = ser.read(ser.in_waiting or 1)
        if chunk:
            buf += chunk
        for text in extract_nmea(buf):
            fields = text.split(",")
            tag = fields[0]
            if len(tag) != 5:
                continue
            kind = tag[2:5]
            talker = tag[:2]
            if kind == "GSV":
                if len(fields) < 3 or fields[2] != "1":
                    continue
                key = "GSV " + talker
            else:
                key = kind
            samples.setdefault(key, []).append(time.monotonic())
    return samples


def summarize(times):
    if len(times) < 2:
        return None
    diffs = sorted(b - a for a, b in zip(times, times[1:]))
    n = len(diffs)
    median = diffs[n // 2] if n % 2 else (diffs[n // 2 - 1] + diffs[n // 2]) / 2.0
    return {
        "n": len(times),
        "hz": 1.0 / median if median > 0 else 0.0,
        "median_ms": median * 1000.0,
        "min_ms": diffs[0] * 1000.0,
        "max_ms": diffs[-1] * 1000.0,
    }


def expected_hz(key, rate):
    name = key.split()[0]
    if name == "GSV":
        return 0.2
    if name in FOLLOW:
        return float(rate)
    if name in ONCE:
        return 1.0
    if name == "GLL":
        return 0.0
    return None


def report(samples, rate):
    print("\nrate %d Hz" % rate)
    print("  %-9s %9s %9s %9s %9s %9s %4s  %s"
          % ("sentence", "expect", "measured", "median", "min", "max", "n",
             "verdict"))

    def order(key):
        name = key.split()[0]
        return (NMEA_ORDER.index(name) if name in NMEA_ORDER else 99, key)

    all_ok = True
    for key in sorted(samples, key=order):
        st = summarize(samples[key])
        exp = expected_hz(key, rate)
        if exp is None:
            verdict = "extra"
        elif exp == 0.0:
            verdict = "FAIL (should be off)"
            all_ok = False
        elif st is None:
            verdict = "too few samples"
            all_ok = False
        else:
            ok = abs(st["hz"] - exp) <= max(0.10 * exp, 0.02)
            verdict = "ok" if ok else "FAIL"
            if not ok:
                all_ok = False
        if st is None:
            print("  %-9s %8s  %s" % (key, "-", verdict))
        else:
            print("  %-9s %7.2fHz %7.2fHz %7.1fms %7.1fms %7.1fms %4d  %s"
                  % (key, exp if exp is not None else 0.0, st["hz"],
                     st["median_ms"], st["min_ms"], st["max_ms"], st["n"],
                     verdict))

    for name in ("GGA", "GSA", "RMC", "VTG", "GST", "ZDA"):
        if name not in samples:
            print("  %-9s %8s  MISSING" % (name, "-"))
            all_ok = False
    if not any(k.startswith("GSV") for k in samples):
        print("  %-9s %8s  MISSING" % ("GSV", "-"))
        all_ok = False

    print("  rate %d Hz: %s" % (rate, "OK" if all_ok else "FAIL"))
    return all_ok


def open_and_find(port):
    for baud in (GNSS_BAUD, 38400, 9600, 230400, 57600, 19200, 4800):
        ser = serial.Serial(port, baud, timeout=0.05)
        time.sleep(0.05)
        ser.reset_input_buffer()
        if ping(ser):
            return ser, baud
        ser.close()
    return None, None


def main():
    if len(sys.argv) < 2:
        sys.exit("usage: python tools/ubx_nmea_rate.py COM25 [RATE ...]")
    port = sys.argv[1]
    rates = [int(a) for a in sys.argv[2:]] or [2, 5, 10]
    for r in rates:
        if r not in (1, 2, 5, 10):
            sys.exit("rate must be 1, 2, 5 or 10 Hz")

    ser, found = open_and_find(port)
    if ser is None:
        sys.exit("no UBX answer at any standard baud")

    print("port %s, receiver answered at %d baud" % (port, found))
    fw = ping(ser)
    if fw:
        print("firmware: %s" % fw)

    legacy = command(ser, CLS_CFG, 0x01,
                     bytes([0xF0, GLL, 0, 0, 0, 0, 0, 0])) == "ACK"
    print("config path: %s" % ("classic CFG-*" if legacy else "CFG-VALSET keys"))

    if not set_uart1(ser, legacy):
        sys.exit("UART1 did not answer at %d baud after reconfiguration"
                 % GNSS_BAUD)
    print("UART1 at %d baud: UBX+RTCM3 in, UBX+NMEA out" % GNSS_BAUD)

    overall = True
    for rate in rates:
        if not configure(ser, legacy, rate):
            print("warning: some configuration messages were not acknowledged"
                  " at %d Hz" % rate)
        time.sleep(0.5)
        ser.reset_input_buffer()
        time.sleep(0.5)
        ser.reset_input_buffer()
        print("\nmeasuring %d Hz for %.0f s ..." % (rate, WINDOW_S))
        samples = measure(ser, WINDOW_S)
        if not report(samples, rate):
            overall = False

    ser.close()
    print("\nRESULT: %s"
          % ("OK - all sentence intervals match"
             if overall else "FAIL - see the rows above"))
    return 0 if overall else 1


if __name__ == "__main__":
    sys.exit(main())
