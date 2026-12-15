#!/usr/bin/env python3
"""Sync UTC time + time zone to a watch running OpenE87 (OpenE87 protocol v1 over Qix FD02).

Writes only to a device advertising a name that starts with "OpenE87" (same gate as the
phone apps). Sends exactly: F0 HELLO and F1 SET_TIME [utc LE32][tz_min LE16][dst].
"""
import asyncio
import json
import struct
import sys
import time
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e87_flash_reader as R  # noqa: E402

# Standard (non-DST) offset of this computer's time zone, in minutes; override with DW_TZ_MIN.
# DW_DST: 0 = none, 1 = EU rule, 2 = US rule (see firmware/core/dw_time.h).
TZ_MIN = int(os.environ.get("DW_TZ_MIN", round(-time.timezone / 60)))
DST = int(os.environ.get("DW_DST", "1"))


async def main():
    from bleak import BleakScanner, BleakClient
    found = {}

    def cb(d, a):
        if (a.local_name or d.name or "").startswith("OpenE87"):
            found[d.address] = (a.local_name or d.name, a.rssi,
                                {hex(k): v.hex() for k, v in a.manufacturer_data.items()})

    async with BleakScanner(cb):
        await asyncio.sleep(6)
    rep = {"seen": found}
    if not found:
        rep["error"] = "no device named OpenE87* (open the PHONE page on the watch)"
        print(json.dumps(rep, indent=2)); return 2
    addr = next(iter(found))
    async with BleakClient(addr, timeout=30) as c:
        q, st = asyncio.Queue(), R.QixStream()
        raw = []
        rep["services"] = {s.uuid: [(ch.uuid, ch.handle, ch.properties) for ch in s.characteristics]
                           for s in c.services}
        print(json.dumps(rep["services"], indent=1), flush=True)
        wr = [ch for s_ in c.services for ch in s_.characteristics
              if ch.uuid.lower() == R.FD02 and ("write-without-response" in ch.properties or "write" in ch.properties)]
        rep["fd02_handles"] = [(ch.handle, ch.properties) for ch in wr]
        fd02 = wr[0] if wr else R.FD02
        rep["mtu"] = c.mtu_size

        def on(sender, d):
            raw.append(f"{getattr(sender, 'uuid', sender)}:{bytes(d).hex()}")
            for f in st.feed(bytes(d)):
                q.put_nowait(f)
        for ch in (R.FD01, R.FD03):
            try:
                await c.start_notify(ch, on)
            except Exception as e:  # noqa: BLE001
                rep.setdefault("notify_err", []).append(f"{ch[4:8]}: {e}")
        rep["raw_rx"] = raw
        use_resp = [False]

        async def call(cmd, pl, want):
            await c.write_gatt_char(fd02, R.qix_encode(0, cmd, pl), response=use_resp[0])
            end = time.monotonic() + 6
            while time.monotonic() < end:
                try:
                    f = await asyncio.wait_for(q.get(), end - time.monotonic())
                except asyncio.TimeoutError:
                    break
                if f[1] == want:
                    return f[2].hex()
            return None

        rep["hello"] = await call(0xF0, b"", 0xF8)
        if rep["hello"] is None:
            pass
        utc = int(time.time())
        rep["utc"] = utc
        rep["set_time"] = await call(0xF1, struct.pack("<IhB", utc, TZ_MIN, DST), 0xF9)
    print(json.dumps(rep, indent=2))
    return 0 if rep.get("set_time") == "00" else 3


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
