"""Capture boot log from the XIAO ESP32C6 over its native USB CDC port.

Usage:
    python tools/boot_log.py [COMport] [seconds]

Toggles DTR/RTS the classic ESP way to trigger a hard reset, then dumps
everything the firmware prints for the given time. Does not require
PlatformIO (plain pyserial).
"""
import sys
import time

import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM24"
seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0

ser = serial.Serial(port, 115200, timeout=0.2)

# Hard reset into the app: RTS controls EN. Pulse it low, release low, then
# release high -> chip restarts and runs from flash (no download mode).
ser.dtr = False
ser.rts = True
time.sleep(0.1)
ser.rts = False
time.sleep(0.05)
ser.reset_input_buffer()

deadline = time.time() + seconds
buf = b""
while time.time() < deadline:
    chunk = ser.read(4096)
    if chunk:
        sys.stdout.write(chunk.decode("utf-8", errors="replace"))
        sys.stdout.flush()
        buf += chunk

ser.close()
sys.stderr.write(f"\n--- captured {len(buf)} bytes from {port} ---\n")
