"""Scan for BLE advertisements and print every device seen for a few seconds.

Usage:
    python tools/ble_scan.py [seconds]

Built to answer "is the rover actually advertising?" from the PC side,
without a phone in the loop. Uses bleak -> the PC's own Bluetooth adapter.
"""
import asyncio
import sys
import time

from bleak import BleakScanner


def cb(device, adv):
    name = device.name or "<no name>"
    svc = adv.service_uuids
    print(f"{name:24} {device.address}  rssi={adv.rssi}  svcs={svc}")


async def main():
    seconds = float(sys.argv[1]) if len(sys.argv) > 1 else 10.0
    print(f"scanning {seconds:.0f} s ...")
    found = await BleakScanner.discover(timeout=seconds, callback=cb)
    print(f"--- {len(found)} unique devices ---")
    hits = [d for d in found if d.name and "RTK" in d.name.upper()]
    for d in hits:
        print(f"RTK MATCH: {d.name} {d.address}")
    if not hits:
        print("no *RTK* device seen")


asyncio.run(main())
