"""Watch what an F9P does with the RTCM corrections arriving on its port.

Usage:
    python tools/ws_rtcm_check.py 192.168.4.1 [seconds]

The rover's WebSocket bridge is byte-transparent, so UBX commands can be sent
through it and reach UART1 - the same port the phone's corrections arrive on.
This turns on UBX-RXM-RTCM, which the receiver answers once per correction
message with a verdict (CRC ok, message used, message unknown), and prints a
tally.

Reading the tally:
  * nothing at all           - no RTCM is reaching the receiver
  * msgUsed = 0 for all      - the stream arrives but the RTK engine ignores it
                               (unsupported message types, wrong datum, ...)
  * msgUsed > 0, still no fix - corrections are understood, so the problem is
                               geometry: baseline length, satellite count or
                               antenna placement

RXM-RTCM is enabled in the RAM layer only and turned off again at the end.
"""
import asyncio
import collections
import sys

import websockets

SYNC = b"\xb5\x62"
CLS_CFG, ID_VALSET = 0x06, 0x8A
CLS_RXM, ID_RTCM = 0x02, 0x32

# CFG-MSGOUT-UBX_RXM_RTCM_UART1 (U1) - corrections come in on UART1, and the
# verdicts are what we want to see.
KEY_MSGOUT_RXM_RTCM_UART1 = 0x2091026B


def frame(cls, mid, payload=b""):
    body = bytes([cls, mid, len(payload) & 0xFF, len(payload) >> 8]) + payload
    a = b = 0
    for byte in body:
        a = (a + byte) & 0xFF
        b = (b + a) & 0xFF
    return SYNC + body + bytes([a, b])


def valset(key, value, layer=0x01):
    payload = bytes([0x00, layer, 0x00, 0x00]) + key.to_bytes(4, "little") + bytes([value])
    return frame(CLS_CFG, ID_VALSET, payload)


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
    seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0

    async with websockets.connect("ws://%s:81/" % host) as ws:
        # Drain whatever NMEA the bridge is already pushing, then configure.
        try:
            while True:
                await asyncio.wait_for(ws.recv(), timeout=0.3)
        except asyncio.TimeoutError:
            pass

        await ws.send(valset(KEY_MSGOUT_RXM_RTCM_UART1, 1))
        await asyncio.sleep(1.0)

        print("listening for RXM-RTCM for %.0f s\n" % seconds)

        by_type = collections.Counter()
        used = 0
        not_used = 0
        bad_crc = 0
        total = 0

        buf = b""
        end = asyncio.get_event_loop().time() + seconds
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
                if (cls, mid) != (CLS_RXM, ID_RTCM):
                    continue
                total += 1
                if len(p) < 8:
                    continue
                msg_type = p[0] | (p[1] << 8)
                flags = p[6]
                crc_failed = bool(flags & 0x01)
                msg_used = bool(flags & 0x02)
                by_type[msg_type] += 1
                if crc_failed:
                    bad_crc += 1
                elif msg_used:
                    used += 1
                else:
                    not_used += 1

        print("RXM-RTCM frames: %d" % total)
        if total:
            print("  used by the engine : %d" % used)
            print("  ignored            : %d" % not_used)
            print("  CRC failures       : %d" % bad_crc)
            print("\n  message types seen (RTCM id -> count):")
            for msg_type, count in sorted(by_type.items()):
                print("    %4d  %5d" % (msg_type, count))
        else:
            print("  nothing - no RTCM is reaching the receiver on this port")

        await ws.send(valset(KEY_MSGOUT_RXM_RTCM_UART1, 0))
        print("\nRXM-RTCM output turned off again")


if __name__ == "__main__":
    asyncio.run(main())
