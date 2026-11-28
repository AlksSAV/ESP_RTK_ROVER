"""Send UBX frames to the receiver through the rover's WebSocket bridge.

Usage:
    python tools/ws_ubx.py 192.168.4.1 reset
    python tools/ws_ubx.py 192.168.4.1 monver

The bridge is byte-transparent, so whatever is written here reaches the GNSS
UART, and whatever the receiver answers comes back in the same socket - UBX
included. Lets a PC on the rover's Wi-Fi AP talk to the receiver without
touching the wiring.

Actions:
    monver  - poll UBX-MON-VER and print the software version
    reset   - UBX-CFG-RST: controlled software reset, GNSS only
    hard    - UBX-CFG-RST: hardware reset (restarts the receiver fully)
"""
import asyncio
import sys

import websockets

SYNC = b"\xb5\x62"


def frame(cls, mid, payload=b""):
    body = bytes([cls, mid, len(payload) & 0xFF, len(payload) >> 8]) + payload
    a = b = 0
    for byte in body:
        a = (a + byte) & 0xFF
        b = (b + a) & 0xFF
    return SYNC + body + bytes([a, b])


def parse(buf):
    out = []
    while True:
        start = buf.find(SYNC)
        if start < 0:
            return out, buf[max(0, len(buf) - 1):]
        buf = buf[start:]
        if len(buf) < 8:
            return out, buf
        length = buf[4] | (buf[5] << 8)
        total = 6 + length + 2
        if len(buf) < total:
            return out, buf
        body = bytes(buf[2 : 6 + length])
        a = b = 0
        for byte in body:
            a = (a + byte) & 0xFF
            b = (b + a) & 0xFF
        if a == buf[total - 2] and b == buf[total - 1]:
            out.append((body[0], body[1], body[4:]))
        buf = buf[total:]


async def main():
    host = sys.argv[1] if len(sys.argv) > 1 else "192.168.4.1"
    action = sys.argv[2] if len(sys.argv) > 2 else "monver"
    uri = "ws://%s:81/" % host

    async with websockets.connect(uri) as ws:
        await asyncio.sleep(0.5)
        try:
            while True:
                await asyncio.wait_for(ws.recv(), timeout=0.2)
        except asyncio.TimeoutError:
            pass

        if action == "monver":
            payload = frame(0x0A, 0x04)
        elif action == "reset":
            payload = frame(0x06, 0x04, bytes([0x00, 0x00, 0x02, 0x00]))
        elif action == "hard":
            payload = frame(0x06, 0x04, bytes([0xFF, 0xFF, 0x04, 0x00]))
        else:
            sys.exit("unknown action %s" % action)

        await ws.send(payload)
        print("sent %d bytes" % len(payload))

        buf = b""
        end = asyncio.get_event_loop().time() + 4.0
        while asyncio.get_event_loop().time() < end:
            try:
                data = await asyncio.wait_for(ws.recv(), timeout=0.5)
            except asyncio.TimeoutError:
                continue
            if isinstance(data, str):
                data = data.encode()
            buf += data
            frames, buf = parse(buf)
            for cls, mid, p in frames:
                if (cls, mid) == (0x0A, 0x04):
                    print("MON-VER software: %s"
                          % p.split(b"\x00")[0].decode(errors="replace"))
                elif (cls, mid) == (0x05, 0x01):
                    print("ACK %02x/%02x" % (p[0], p[1]))
                elif (cls, mid) == (0x05, 0x00):
                    print("NAK %02x/%02x" % (p[0], p[1]))


if __name__ == "__main__":
    asyncio.run(main())
