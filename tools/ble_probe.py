"""Connect to the rover over BLE and verify the Nordic UART Service.

Usage:
    python tools/ble_probe.py [address_or_name]

Default target: ESP32-RTK-D89E (last two MAC octets of this board).
Lists services/characteristics and confirms the NUS trio is discoverable.
"""
import asyncio
import sys

from bleak import BleakClient, BleakScanner

NUS_SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"

target = sys.argv[1] if len(sys.argv) > 1 else "ESP32-RTK-D89E"


async def main():
    print(f"scanning for {target} ...")
    dev = await BleakScanner.find_device_by_name(target, timeout=15.0)
    if dev is None:
        print("NOT FOUND in scan")
        return
    print(f"found: {dev.address}, connecting ...")
    async with BleakClient(dev) as cli:
        print(f"connected={cli.is_connected} mtu={cli.mtu_size}")
        nus = None
        for svc in cli.services:
            print(f"SERVICE {svc.uuid}")
            for ch in svc.characteristics:
                props = ",".join(ch.properties)
                print(f"    CHAR {ch.uuid}  [{props}]")
            if svc.uuid.lower() == NUS_SERVICE:
                nus = svc
        if nus:
            uuids = {c.uuid.lower() for c in nus.characteristics}
            print("NUS service PRESENT:",
                  "RX(write)" if NUS_RX in uuids else "RX missing",
                  "TX(notify)" if NUS_TX in uuids else "TX missing")
        else:
            print("NUS service MISSING")


asyncio.run(main())
