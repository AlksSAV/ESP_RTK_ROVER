"""Subscribe to the rover's BLE TX characteristic and print the NMEA stream.

Usage:
    python tools/ble_rx.py [name] [seconds]

End-to-end link test: what a GIS app sees after connecting and enabling
notifications. Default target ESP32-RTK-D89E.
"""
import asyncio
import sys

from bleak import BleakClient, BleakScanner

NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"

target = sys.argv[1] if len(sys.argv) > 1 else "ESP32-RTK-D89E"
seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 10.0

lines = 0


def cb(_, data):
    global lines
    sys.stdout.write(data.decode("ascii", errors="replace"))
    sys.stdout.flush()
    lines += 1


async def main():
    dev = await BleakScanner.find_device_by_name(target, timeout=15.0)
    if dev is None:
        print(f"NOT FOUND: {target}")
        return
    print(f"connected to {dev.address}, subscribing ...")
    async with BleakClient(dev) as cli:
        await cli.start_notify(NUS_TX, cb)
        await asyncio.sleep(seconds)
        await cli.stop_notify(NUS_TX)
    print(f"--- {lines} notifications ---")


asyncio.run(main())
