"""Find which INTERFACEMODE output mode keeps NMEA flowing on a given port.

Usage:
    python tools/probe_interfacemode.py COM13 COM3

The adapter is assumed to sit on one receiver port (say COM1) while the ESP32
sits on another (COM3). Commands naming a port reach that port remotely, and
the receiver answers on the port the command came in through, so COM3 can be
configured and inspected from COM1.

For every candidate mode the script:
  1. sets it on the target port,
  2. reads LOG COMCONFIG and prints the target port's row,
  3. puts the target port back to COMPASS so the next test starts clean.

RxType / TxType in that row are the port's input / output mode. The point of
the exercise is to find a mode that accepts RTCM3 on input AND still emits
NMEA on output - AUTO AUTO was measured on COM3 killing the output entirely.
"""
import sys
import time

import serial

TARGET = sys.argv[2] if len(sys.argv) > 2 else "COM3"

CANDIDATES = [
    "AUTO AUTO ON",
    "AUTO NMEA ON",
    "RTCMV3 NMEA ON",
    "RTCMV3 RTCMV3 ON",
    "AUTO OFF",
]


def send(ser, cmd, wait=1.2):
    ser.reset_input_buffer()
    ser.write((cmd + "\r\n").encode())
    ser.flush()
    end = time.time() + wait
    buf = b""
    while time.time() < end:
        buf += ser.read(4096)
    return buf.decode("utf-8", "replace")


def port_row(text, port):
    """Pull the LOG COMCONFIG line for `port` out of a transcript."""
    for line in text.splitlines():
        if line.startswith(port + "|"):
            return line.strip()
    return None


def main():
    port = sys.argv[1] if len(sys.argv) > 1 else "COM13"
    ser = serial.Serial(port, 115200, timeout=0.2)
    time.sleep(0.3)

    print("escape hatch on the adapter port")
    out = send(ser, "INTERFACEMODE COMPASS COMPASS ON")
    print("  %s" % ("OK" if "OK!" in out else "no OK, continuing"))

    out = send(ser, "LOG VERSION")
    for line in out.splitlines():
        if "GPSCARD" in line:
            print("receiver: %s" % line.strip())

    print("\nbaseline COMCONFIG (row for %s)" % TARGET)
    out = send(ser, "LOG COMCONFIG")
    print("  %s" % (port_row(out, TARGET) or "not found"))

    print("\nheader: Port|Baud|Parity|Databits|Stopbits|Handshake|"
          "Echo|Breaks|RxType|TxType|Response")
    print("        RxType = input mode, TxType = output mode\n")

    for mode in CANDIDATES:
        cmd = "INTERFACEMODE %s %s" % (TARGET, mode)
        send(ser, cmd, 1.2)
        time.sleep(0.4)
        out = send(ser, "LOG COMCONFIG")
        row = port_row(out, TARGET)
        verdict = "accepted" if row else "NO REPLY to COMCONFIG"
        print("  %-40s -> %s" % (cmd, verdict))
        print("     %s" % (row or ""))

        # Restore so the next candidate starts from a port that parses ASCII.
        send(ser, "INTERFACEMODE %s COMPASS COMPASS ON" % TARGET, 1.2)

    print("\nall ports left in COMPASS")
    send(ser, "INTERFACEMODE COMPASS COMPASS ON", 1.0)
    ser.close()


if __name__ == "__main__":
    main()
