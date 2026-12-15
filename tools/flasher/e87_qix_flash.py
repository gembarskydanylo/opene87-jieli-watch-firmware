#!/usr/bin/env python3
"""E87 Qix OTA flasher (TEST-004.2). WRITES THE WATCH'S CODE PARTITION.

Same path ZRun uses for this watch (Qix FD02: 0xC0 REQ_UPDATE -> 0xC2 chunks -> 0xC5).
Port of jieli-ble-badge-research qix_ble/update_manager.py (`qix flash --oem`).

Safeguards
  * refuses to run without E87_OWNER_FLASH_APPROVED=<today>
  * the .ufw must match a pinned SHA-256 (--sha256) and pass the Qix wrapper checks
  * only the watch whose MAC is in E87_MAC (found in its 0x6DB3 advert) is connected
  * Guard: auth frames, the approved bootstrap set, C0 with exactly this file's 27-byte
    header and C2 chunks whose bytes equal the file at that offset. Nothing else.
  * battery from the bootstrap push (0x27) must be >= --min-battery
  * a dropped link resumes at the same offset WITHOUT a new C0 (C0 re-erases)
  * full TX/RX log to JSON
"""
from __future__ import annotations

import argparse
import asyncio
import binascii
import datetime as _dt
import hashlib
import json
import os
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import e87_flash_reader as R  # noqa: E402

WRAPPER_LEN = 27
MAX_CHUNK = 1024


def validate_wrapper(ufw: bytes) -> None:
    if len(ufw) < WRAPPER_LEN + 16 or ufw[:2] != b"\xbc\xaf" or ufw[2] != 1:
        raise ValueError("not a Qix-wrapped UFW")
    if int.from_bytes(ufw[13:17], "little") != len(ufw) - WRAPPER_LEN:
        raise ValueError("wrapper size mismatch")
    if (binascii.crc_hqx(ufw[WRAPPER_LEN:], 0xFFFF) & 0xFFFF) != int.from_bytes(ufw[25:27], "little"):
        raise ValueError("wrapper CRC mismatch")
    if b"JLUFW" not in ufw[WRAPPER_LEN:]:
        raise ValueError("JLUFW magic missing")


class OtaFlag:
    def __init__(self):
        self.serial = 0

    def next(self, is_long: bool) -> int:
        s = 0 if self.serial == 16 else self.serial
        self.serial = s + 1
        return ((s << 3) | (int(is_long) << 2) | 1) & 0xFF


class FlashGuard(R.Guard):
    def __init__(self, ufw: bytes):
        super().__init__(allow_bootstrap=True)
        self.header = ufw[:WRAPPER_LEN]
        self.payload = ufw[WRAPPER_LEN:]

    def check(self, char, data):
        if char == R.FD02:
            fr = R.qix_decode(data)
            if fr is not None and len(data) == 6 + len(fr[2]):
                _f, cmd, pl = fr
                if cmd == 0xC0:
                    if pl == self.header:
                        return
                    raise R.Blocked("C0 with a different header")
                if cmd == 0xC2:
                    if len(pl) >= 8:
                        size, off = struct.unpack("<II", pl[:8])
                        if 0 < size <= MAX_CHUNK and size == len(pl) - 8 and \
                                pl[8:] == self.payload[off:off + size]:
                            return
                    raise R.Blocked("C2 chunk does not match the approved file")
                if cmd in (0xA0, 0xAA, 0xA6):
                    raise R.Blocked(f"0x{cmd:02X} not allowed in flasher")
        super().check(char, data)


class Flasher:
    def __init__(self, client, guard: FlashGuard, rep: dict):
        self.s = R.Session(client, guard)
        self.g = guard
        self.rep = rep
        self.flag = OtaFlag()

    async def send(self, cmd, payload, want, timeout):
        data = R.qix_encode(self.flag.next(len(payload) + 6 > 20), cmd, payload)
        self.g.check(R.FD02, data)
        await self.s.c.write_gatt_char(R.FD02, data, response=True)
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                fr = await asyncio.wait_for(self.s.qix.get(), end - time.monotonic())
            except asyncio.TimeoutError:
                break
            if fr[1] in want:
                return fr
            self.rep.setdefault("rx_other", []).append(f"{fr[1]:02x}:{fr[2][:16].hex()}")
        return None


async def connect(dev_address):
    from bleak import BleakClient
    last = None
    for _ in range(3):
        try:
            c = BleakClient(dev_address, timeout=30.0)
            await c.connect()
            return c
        except Exception as e:  # noqa: BLE001
            last = e
            await asyncio.sleep(3)
    raise RuntimeError(f"connect failed: {last}")


async def run(args, ufw, rep):
    dev = await R.find_target(args.uuid, args.scan_time)
    if dev is None:
        rep["error"] = "E87 with E87_MAC not found (MAC check)"
        return 2
    g = FlashGuard(ufw)
    c = await connect(dev.address)
    f = Flasher(c, g, rep)
    try:
        await f.s.start()
        rep["stage"] = "auth"
        rep["auth"] = await f.s.auth()
        if not rep["auth"].get("ok"):
            return 3
        rep["stage"] = "bootstrap"
        await f.s.bootstrap()
        bat = [x for x in f.s.rx_log if x.split("/", 1)[-1].startswith("27:")]  # any flag byte (stock 09, OpenE87 A 00)
        rep["battery_frames"] = bat
        level = int(bat[-1].split(":")[1][2:4], 16) if bat else None
        rep["battery"] = level
        if level is None or level < args.min_battery:
            rep["error"] = f"battery {level} < {args.min_battery} (or unknown): not flashing"
            return 4
        if args.dry_run:
            rep["stage"] = "dry-run: stopped before REQ_UPDATE"
            return 0

        rep["stage"] = "REQ_UPDATE"
        t0 = time.monotonic()
        r = await f.send(0xC0, g.header, (0xC1,), args.req_timeout)
        if r is None or len(r[2]) < 9:
            rep["error"] = f"no/short RET_UPDATE: {r}"
            return 5
        state, allow, offset = struct.unpack(">BII", r[2][:9])
        rep["ret_update"] = {"state": state, "allow": allow, "offset": offset,
                             "ms": round((time.monotonic() - t0) * 1000)}
        if state != 1 or allow == 0:
            rep["error"] = "watch refused the update (nothing written by the transfer)"
            return 6

        rep["stage"] = "transfer"
        total = len(g.payload)
        reconnects = 0
        final = None
        while offset < total:
            size = min(allow, MAX_CHUNK, total - offset)
            pl = struct.pack("<II", size, offset) + g.payload[offset:offset + size]
            last = offset + size >= total
            try:
                r = await f.send(0xC2, pl, (0xC3, 0xC5) if last else (0xC3,), args.chunk_timeout)
                if r is None:
                    raise TimeoutError(f"no C3 at {offset}")
            except Exception as e:  # noqa: BLE001  link drop / stall -> resume same offset
                reconnects += 1
                rep.setdefault("reconnects", []).append(f"{offset}: {type(e).__name__}: {e}")
                if reconnects > args.max_reconnects:
                    rep["error"] = f"transfer stalled at {offset}/{total}"
                    return 7
                try:
                    await c.disconnect()
                except Exception:  # noqa: BLE001
                    pass
                await asyncio.sleep(2)
                c = await connect(dev.address)
                f.s.c = c
                await f.s.start()
                continue
            if r[1] == 0xC5:
                final = r
                break
            cs, nxt = struct.unpack("<BI", r[2][:5])
            if cs != 0:
                rep["error"] = f"chunk state {cs} at {offset}"
                return 8
            offset = nxt
            if offset // 65536 != (offset - size) // 65536:
                print(f"  {offset}/{total} ({100 * offset // total}%)", flush=True)
        rep["stage"] = "result"
        if final is None:
            end = time.monotonic() + args.final_timeout
            while time.monotonic() < end and final is None:
                try:
                    fr = await asyncio.wait_for(f.s.qix.get(), end - time.monotonic())
                    if fr[1] == 0xC5:
                        final = fr
                except asyncio.TimeoutError:
                    break
        rep["result"] = final[2].hex() if final else None
        if not final or not final[2] or final[2][0] != 0:
            rep["error"] = "no success result from the watch"
            return 9
        rep["stage"] = "done: watch reboots into the loader, then into the new firmware"
        return 0
    finally:
        rep["rx_log"] = f.s.rx_log
        rep["tx_count"] = len(g.tx_log)
        try:
            await c.disconnect()
        except Exception:  # noqa: BLE001
            pass


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("ufw")
    ap.add_argument("--sha256", required=True)
    ap.add_argument("--uuid", default=os.environ.get("E87_UUID"))
    ap.add_argument("--scan-time", type=float, default=25.0)
    ap.add_argument("--min-battery", type=int, default=50)
    ap.add_argument("--req-timeout", type=float, default=20.0)
    ap.add_argument("--chunk-timeout", type=float, default=8.0)
    ap.add_argument("--final-timeout", type=float, default=60.0)
    ap.add_argument("--max-reconnects", type=int, default=6)
    ap.add_argument("--dry-run", action="store_true", help="auth + bootstrap + battery only")
    ap.add_argument("--outdir", default=".")
    args = ap.parse_args(argv)
    ufw = open(args.ufw, "rb").read()
    if hashlib.sha256(ufw).hexdigest() != args.sha256.lower():
        print("REFUSED: file SHA-256 does not match --sha256", file=sys.stderr)
        return 11
    validate_wrapper(ufw)
    if os.environ.get("E87_OWNER_FLASH_APPROVED") != _dt.date.today().isoformat():
        print("REFUSED: needs E87_OWNER_FLASH_APPROVED=<today>", file=sys.stderr)
        return 10
    rep = {"tool": "e87_qix_flash", "file": os.path.basename(args.ufw), "sha256": args.sha256,
           "dry_run": args.dry_run, "started": _dt.datetime.now().isoformat()}
    try:
        rc = asyncio.run(run(args, ufw, rep))
    except Exception as e:  # noqa: BLE001
        rep["error"] = f"{type(e).__name__}: {e}"
        rc = 12
    rep["finished"] = _dt.datetime.now().isoformat()
    with open(os.path.join(args.outdir, f"qix-flash-{'dry' if args.dry_run else 'real'}.json"), "w") as fh:
        json.dump(rep, fh, indent=2)
    print(json.dumps({k: v for k, v in rep.items() if k not in ("rx_log",)}, indent=2))
    return rc


if __name__ == "__main__":
    sys.exit(main())
