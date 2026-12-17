"""Replay the firmware's boot sequence against a receiver over serial.

Mirrors gnssInit() in src/gnss_init.cpp command for command, so the whole
kCommands[] table gets exercised on real hardware without flashing an ESP32.
Reports accepted / rejected / silent per command and the resulting verdict.

Nothing is persisted unless SAVECONFIG lands, and that is reported explicitly.

Usage: python tools/replay_boot.py COM13 [COM3] [RATE]

The second argument is the receiver port the ESP32 is wired to (GNSS_CMD_PORT,
COM3 by default). The adapter usually sits on a different port, and commands
that name a port reach it remotely - which is exactly the mismatch that left
the rover configuring COM1 while the ESP32 listened on COM3.

The third argument is the NMEA rate in hertz (1, 2, 5 or 10) and defaults to 1,
the same as a fresh unit. It sets SET PVTFREQ / SET RTKFREQ and the ONTIME
period of GGA, GSA, RMC and VTG; GST and ZDA stay at 1 Hz and GSV is asked for
once every 5 seconds (0.2 Hz), the same split the firmware uses.
"""
import sys
import time

import serial

BAUD = 115200
WAIT_MS = 0.6  # GNSS_CMD_WAIT_MS


def commands(port, rate=1):
    # (command, expect_reply, max_retries) - keep in sync with src/gnss_init.cpp
    # `rate` is the NMEA rate in hertz; the log period it turns into is the same
    # table the firmware uses (gnssRatePeriod in src/gnss_settings.cpp).
    period = {1: "1", 2: "0.5", 5: "0.2", 10: "0.1"}[rate]
    return [
        ("UNLOGALL " + port, True, 2),
        ("UNLOGALL COM2", False, 1),
        ("UNLOGALL COM3", False, 1),
        ("FIX NONE", True, 1),
        ("SET APPSCENE Survey", True, 2),
        ("UNLOCKOUTALL", True, 1),
        ("SET PVTFREQ %dHz" % rate, True, 1),
        ("SET RTKFREQ %dHz" % rate, True, 1),
        ("RTKSOURCE RTCMV3 ANY", True, 1),
        ("SET SIGNAL SBAS OFF", True, 1),
        ("LOG %s GPGGA ONTIME %s" % (port, period), True, 1),
        ("LOG %s GPGST ONTIME 1" % port, True, 1),
        ("LOG %s GPGSA ONTIME %s" % (port, period), True, 1),
        ("LOG %s GPGSV ONTIME 5" % port, True, 1),
        ("LOG %s GPRMC ONTIME %s" % (port, period), True, 1),
        ("LOG %s GPVTG ONTIME %s" % (port, period), True, 1),
        ("LOG %s GPZDA ONTIME 1" % port, True, 1),
        ("LOG COMCONFIG", True, 1),
        # USE_PPS is 0 in the firmware by default, so PPSCONTROL is not sent
        # there either. It is sent here because a bench run can confirm the
        # receiver accepts it before anyone wires a pulse.
        ("PPSCONTROL ENABLE POSITIVE 1 1000 1", True, 1),
        ("SAVECONFIG", True, 1),
        # The second mode word is the port OUTPUT. AUTO AUTO leaves TxType 27
        # and the receiver then emits no NMEA - see COMMANDS.md.
        ("INTERFACEMODE %s AUTO NMEA ON" % port, False, 1),
    ]


NONE, OK, REJECTED = "NONE", "OK", "REJECTED"


def drain(ser):
    while ser.in_waiting:
        ser.read(ser.in_waiting)


def send(ser, cmd, wait):
    drain(ser)
    ser.write(cmd.encode("ascii") + b"\r\n")
    ser.flush()
    deadline = time.time() + wait
    buf = b""
    while time.time() < deadline:
        chunk = ser.read(ser.in_waiting or 1)
        if chunk:
            buf += chunk
        else:
            time.sleep(0.005)
    text = buf.decode("ascii", "replace")
    if not text.strip():
        return NONE, ""
    if "Invalid" in text or "Error!" in text:
        return REJECTED, text
    return OK, text


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    port = sys.argv[1]
    # The receiver port the ESP32 is wired to (GNSS_CMD_PORT in src/config.h).
    gnss_port = sys.argv[2] if len(sys.argv) > 2 else "COM3"
    # NMEA rate in hertz: 1 / 2 / 5 / 10, the values the dashboard offers.
    rate = int(sys.argv[3]) if len(sys.argv) > 3 else 1

    ser = serial.Serial(port, BAUD, timeout=0.05)
    print(f"replaying the boot sequence on {port} @{BAUD} 8N1")
    print(f"receiver port under test: {gnss_port}, NMEA rate {rate} Hz\n")

    # preamble, exactly as gnssInit()
    send(ser, "INTERFACEMODE COMPASS COMPASS ON", 1.0)
    r, _ = send(ser, "LOG VERSION", 1.0)
    print(f"gate LOG VERSION: {r}")
    if r == NONE:
        print("ABORT: no reply, the rest of the sequence cannot land")
        ser.close()
        return 2
    print()

    rejected = 0
    silent = 0
    rows = []

    for cmd, expect_reply, max_retries in commands(gnss_port, rate):
        r = NONE
        for _ in range(max_retries):
            r, text = send(ser, cmd, WAIT_MS)
            if r != NONE or not expect_reply:
                break
        if r == REJECTED:
            rejected += 1
        elif r == NONE and expect_reply:
            silent += 1
        mark = {OK: "ok", REJECTED: "REJECTED", NONE: "silent"}[r]
        rows.append((cmd, mark, expect_reply))
        print(f"  {mark:9s} {cmd}")

    print()
    print(f"rejected={rejected} silent={silent}")
    if silent >= 3:
        print("VERDICT: NO REPLY - the link died mid-sequence")
    elif rejected:
        print("VERDICT: WARN - some commands are not supported by this build")
    else:
        print("VERDICT: OK - every command was accepted")

    # The port is now in AUTO and parses nothing. Leave it reachable.
    send(ser, "INTERFACEMODE COMPASS COMPASS ON", 1.5)
    r, _ = send(ser, "LOG VERSION", 1.0)
    print(f"escape hatch: {'restored' if r == OK else 'FAILED - power-cycle the receiver'}")

    print()
    print("SAVECONFIG was sent while the port still parsed ASCII, so the")
    print("configuration above should survive a power cycle. Verify with:")
    print("  python tools/probe_k803.py <port> \"LOG LOGLIST\"")

    ser.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
