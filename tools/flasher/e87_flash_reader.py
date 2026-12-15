#!/usr/bin/env python3
"""E87 Flash Reader — read-only copy of the E87 NOR flash over BLE (TEST-004.2).

STATUS: PREPARED, NEVER RUN ON THE DEVICE. Running it needs the owner's separate,
explicit approval (see README.md). Without E87_OWNER_APPROVED=<today's date> it refuses
to connect.

What goes on the air, and nothing else (enforced by Guard, see ALLOW rules):
  * JieLi 6-step auth on AE01 (what ZRun does on every connect)
  * RCSP GET_TARGET_INFO 0x03 / GET_SYS_INFO 0x07 (queries)
  * Qix REQ_BADGE_INFO 0xC6 [01]
  * only with --bootstrap: the community connect sequence (RCSP 0x06 [02 00 01],
    Qix 0x02 set time, 0x16 [01], 0x29 [80], 0x20 [ff 07], 0xFF [22 00]/[24 00],
    0xDC [0c] and one verbatim trigger frame). It sets the watch clock to now.
  * Qix SET_TEST_MODE 0xA0 [01]  (RAM flag; cleared by power-off/on)
  * Qix TEST_GET_FLASH 0xAA <addr LE32><len LE32>, addr+len <= 4 MiB, len <= 512
  * Qix TEST_CLOSE 0xA6 []
Everything else is refused before it reaches the radio, in particular TEST_RESTORE
0xA5, TEST_UNTIED 0xA7, TEST_RESTART 0xA8, REQ_UPDATE 0xC0, unbind 0x62, any RCSP
OTA/file/erase command and any raw frame.

Phases:
  --phase probe   read 0x000000..0x001000 (4 KiB) once: proves the command works and
                  shows whether bytes are raw (SFC-scrambled) or decrypted.
  --phase full    read the whole 4 MiB twice (passes A and B), compare, write
                  e87-1638-flash-A.bin / -B.bin + report. Resumable per pass.
After any phase: power the watch off and on (clears TEST_MODE, otherwise the stock
firmware silently refuses updates).
"""
from __future__ import annotations

import argparse
import asyncio
import datetime as _dt
import hashlib
import json
import os
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

FLASH_SIZE = 0x400000
MAX_CHUNK = 512

QIX_SVC = "c2e6fd00-e966-1000-8000-bef9c223df6a"
FD01 = "c2e6fd01-e966-1000-8000-bef9c223df6a"
FD02 = "c2e6fd02-e966-1000-8000-bef9c223df6a"
FD03 = "c2e6fd03-e966-1000-8000-bef9c223df6a"
AE01 = "0000ae01-0000-1000-8000-00805f9b34fb"
AE02 = "0000ae02-0000-1000-8000-00805f9b34fb"

def _mac_from_env() -> bytes:
    """Bluetooth MAC of YOUR watch (E87_MAC=AA:BB:CC:DD:EE:FF). Only that unit is touched."""
    raw = os.environ.get("E87_MAC", "").replace(":", "").replace("-", "").strip()
    if len(raw) != 12:
        return b""
    return bytes.fromhex(raw)


EXPECTED_MAC = _mac_from_env()
COMMUNITY_TRIGGER = bytes([0x9E, 0xBD, 0x0B, 0x60, 0x0D, 0x00, 0x03])
AUTH_STEP3 = bytes.fromhex("0270617373")


# ---- Qix frame ------------------------------------------------------------
def qix_encode(flags: int, cmd: int, payload: bytes = b"") -> bytes:
    body = bytes([flags & 0xFF, cmd & 0xFF]) + len(payload).to_bytes(2, "little") + payload
    return bytes([0x9E, sum(body) & 0xFF]) + body


def qix_decode(raw: bytes):
    """Return (flags, cmd, payload) or None if not a complete valid frame."""
    if len(raw) < 6 or raw[0] != 0x9E:
        return None
    ln = int.from_bytes(raw[4:6], "little")
    if len(raw) < 6 + ln or (sum(raw[2:6 + ln]) & 0xFF) != raw[1]:
        return None
    return raw[2], raw[3], bytes(raw[6:6 + ln])


class QixStream:
    """Reassembles Qix frames from notification fragments."""

    def __init__(self):
        self.buf = bytearray()

    def feed(self, data: bytes) -> list:
        self.buf += data
        out = []
        while True:
            i = self.buf.find(0x9E)
            if i < 0:
                self.buf.clear()
                return out
            del self.buf[:i]
            if len(self.buf) < 6:
                return out
            ln = int.from_bytes(self.buf[4:6], "little")
            if ln > 4096:                       # garbage magic: skip it
                del self.buf[:1]
                continue
            if len(self.buf) < 6 + ln:
                return out
            fr = qix_decode(bytes(self.buf[:6 + ln]))
            if fr is None:
                del self.buf[:1]
                continue
            out.append(fr)
            del self.buf[:6 + ln]


def rcsp_encode(flag: int, cmd: int, payload: bytes) -> bytes:
    return b"\xfe\xdc\xba" + bytes([flag, cmd]) + len(payload).to_bytes(2, "big") + payload + b"\xef"


# ---- Guard ----------------------------------------------------------------
QIX_FIXED = {                                    # (cmd, payload) allowed verbatim
    (0xC6, b"\x01"), (0x16, b"\x01"), (0x29, b"\x80"), (0x20, b"\xff\x07"),
    (0xFF, b"\x22\x00"), (0xFF, b"\x24\x00"), (0xDC, b"\x0c"),
    (0xA0, b"\x01"), (0xA6, b""),
}
BOOTSTRAP_ONLY_QIX = {0x02, 0x16, 0x29, 0x20, 0xFF, 0xDC}
RCSP_FIXED = {
    rcsp_encode(0xC0, 0x03, bytes([0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0x01])),
    rcsp_encode(0xC0, 0x07, bytes([0x02, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF])),
}
RCSP_BOOTSTRAP = rcsp_encode(0xC0, 0x06, bytes([0x02, 0x00, 0x01]))


class Blocked(PermissionError):
    pass


class Guard:
    def __init__(self, allow_bootstrap: bool = False):
        self.allow_bootstrap = allow_bootstrap
        self.tx_log: list[dict] = []

    def check(self, char: str, data: bytes) -> None:
        if char == AE01:
            if data == AUTH_STEP3 or data in RCSP_FIXED:
                return
            if len(data) == 17 and data[0] in (0x00, 0x01):
                return                                   # auth step 1 / 5 (shape)
            if self.allow_bootstrap and data == RCSP_BOOTSTRAP:
                return
            raise Blocked(f"AE01 {data.hex()}")
        if char == FD02:
            if self.allow_bootstrap and data == COMMUNITY_TRIGGER:
                return
            fr = qix_decode(data)
            if fr is None or len(data) != 6 + len(fr[2]):
                raise Blocked(f"FD02 malformed {data.hex()}")
            _flags, cmd, pl = fr
            if cmd in BOOTSTRAP_ONLY_QIX and not self.allow_bootstrap:
                raise Blocked(f"FD02 cmd 0x{cmd:02X} needs --bootstrap")
            if (cmd, pl) in QIX_FIXED:
                return
            if cmd == 0x02 and len(pl) == 7:              # set time (bootstrap)
                y = pl[0] | pl[1] << 8
                if 2024 <= y <= 2100 and 1 <= pl[2] <= 12 and 1 <= pl[3] <= 31 \
                        and pl[5] < 24 and pl[6] < 60:
                    return
            if cmd == 0xAA and len(pl) == 8:              # TEST_GET_FLASH
                addr, ln = struct.unpack("<II", pl)
                if 0 < ln <= MAX_CHUNK and addr + ln <= FLASH_SIZE:
                    return
            raise Blocked(f"FD02 cmd 0x{cmd:02X} {pl.hex()}")
        raise Blocked(f"write to {char}")

    async def write(self, client, char: str, data: bytes, log: bool = True) -> None:
        self.check(char, data)
        if log:
            self.tx_log.append({"t": time.time(), "char": char[4:8], "hex": data.hex()})
        await client.write_gatt_char(char, data, response=False)


# ---- Device session ---------------------------------------------------------
class Session:
    def __init__(self, client, guard: Guard):
        self.c, self.g = client, guard
        self.qix: asyncio.Queue = asyncio.Queue()
        self.ae: asyncio.Queue = asyncio.Queue()
        self.stream = QixStream()
        self.rx_sample: list[str] = []
        self.rx_log: list[str] = []

    def on_fd(self, _s, data):
        for fr in self.stream.feed(bytes(data)):
            if len(self.rx_log) < 60:
                self.rx_log.append(f"{fr[0]:02x}/{fr[1]:02x}:{fr[2][:24].hex()}")
            self.qix.put_nowait(fr)

    def on_ae(self, _s, data):
        self.ae.put_nowait(bytes(data))

    async def start(self):
        await self.c.start_notify(FD01, self.on_fd)
        try:
            await self.c.start_notify(FD03, self.on_fd)
        except Exception:
            pass
        await self.c.start_notify(AE02, self.on_ae)

    async def qix_cmd(self, flags, cmd, payload, want, timeout, log=True):
        await self.g.write(self.c, FD02, qix_encode(flags, cmd, payload), log=log)
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                fr = await asyncio.wait_for(self.qix.get(), end - time.monotonic())
            except asyncio.TimeoutError:
                break
            if want is None or fr[1] == want:
                return fr
        return None

    async def wait_ae(self, pred, timeout):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                d = await asyncio.wait_for(self.ae.get(), end - time.monotonic())
            except asyncio.TimeoutError:
                return None
            if pred(d):
                return d
        return None

    async def auth(self) -> dict:
        from jl_auth_min import JlCipher
        ci = JlCipher()
        rnd = os.urandom(16)
        await self.g.write(self.c, AE01, b"\x00" + rnd)
        s2 = await self.wait_ae(lambda d: len(d) == 17 and d[0] == 1, 5)
        if not s2:
            return {"ok": False, "step": 2}
        await self.g.write(self.c, AE01, AUTH_STEP3)
        s4 = await self.wait_ae(lambda d: len(d) == 17 and d[0] == 0, 5)
        if not s4:
            return {"ok": False, "step": 4}
        await self.g.write(self.c, AE01, b"\x01" + ci.encrypt(s4[1:]))
        s6 = await self.wait_ae(lambda d: d == AUTH_STEP3, 5)
        return {"ok": bool(s6), "device_valid": s2[1:] == ci.encrypt(rnd)}

    async def bootstrap(self) -> None:
        now = _dt.datetime.now()
        w = lambda ch, d: self.g.write(self.c, ch, d)  # noqa: E731
        await w(AE01, RCSP_BOOTSTRAP)
        await w(FD02, COMMUNITY_TRIGGER)
        await asyncio.sleep(1.0)
        tp = bytes([now.year & 0xFF, now.year >> 8, now.month, now.day, 0, now.hour, now.minute])
        await w(FD02, qix_encode(0x08, 0x02, tp)); await asyncio.sleep(0.02)
        await w(FD02, qix_encode(0x08, 0x16, b"\x01")); await asyncio.sleep(0.02)
        await w(FD02, qix_encode(0x0B, 0x29, b"\x80")); await asyncio.sleep(0.2)
        await w(AE01, rcsp_encode(0xC0, 0x03, bytes([1, 0xFF, 0xFF, 0xFF, 0xFF, 1])))
        await w(FD02, qix_encode(0x0B, 0xC6, b"\x01")); await asyncio.sleep(0.02)
        await w(FD02, qix_encode(0x08, 0x20, b"\xff\x07")); await asyncio.sleep(1.0)
        await w(AE01, rcsp_encode(0xC0, 0x07, bytes([2, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF])))
        await w(FD02, qix_encode(0x08, 0xFF, b"\x22\x00")); await asyncio.sleep(0.04)
        await w(FD02, qix_encode(0x08, 0xFF, b"\x24\x00")); await asyncio.sleep(1.0)
        await w(FD02, qix_encode(0x0B, 0x29, b"\x80")); await asyncio.sleep(0.4)
        await w(FD02, qix_encode(0x0B, 0xC6, b"\x01")); await asyncio.sleep(1.0)
        await w(FD02, qix_encode(0x0B, 0xDC, b"\x0c")); await asyncio.sleep(1.5)
        while not self.qix.empty():
            self.qix.get_nowait()

    async def read_chunk(self, addr: int, ln: int, retries: int = 3):
        for _ in range(retries):
            fr = await self.qix_cmd(0, 0xAA, struct.pack("<II", addr, ln), 0xAA, 4.0, log=False)
            if fr is not None:
                if len(self.rx_sample) < 4:
                    self.rx_sample.append(fr[2][:64].hex())
                return fr[2]
        return None


# ---- Analysis (offline, also used by tests) ---------------------------------
def analyze(blob: bytes) -> dict:
    out = {"size": len(blob), "sha256": hashlib.sha256(blob).hexdigest(),
           "ff_ratio": round(blob.count(0xFF) / max(1, len(blob)), 4),
           "zero_ratio": round(blob.count(0) / max(1, len(blob)), 4)}
    out["header_59febf9f"] = blob[:4] == bytes.fromhex("59febf9f")
    out["chip_name"] = blob[0x10:0x18].split(b"\xff")[0].decode("ascii", "replace")
    for name in ("uboot.boot", "flash.bin", "isd_config", "lcflash_ota.bin", "BTIF"):
        i = blob.find(name.encode())
        out[f"str_{name}"] = hex(i) if i >= 0 else None
    mac = ([hex(i) for i in _findall(blob, EXPECTED_MAC)] +
           [hex(i) for i in _findall(blob, EXPECTED_MAC[::-1])]) if EXPECTED_MAC else []
    out["our_mac_offsets"] = mac[:8]
    return out


def _findall(b: bytes, pat: bytes):
    i = b.find(pat)
    while i >= 0:
        yield i
        i = b.find(pat, i + 1)


# ---- Main --------------------------------------------------------------------
def _approved() -> bool:
    return os.environ.get("E87_OWNER_APPROVED") == _dt.date.today().isoformat()


SEEN: dict = {}


async def find_target(uuid, scan_time):
    from bleak import BleakScanner
    found = {}

    def cb(dev, adv):
        SEEN.setdefault("_all_devices", set()).add(dev.address)
        if 0x6DB3 in adv.manufacturer_data or (adv.local_name or "").upper().startswith("E87"):
            SEEN[dev.address] = {"name": adv.local_name, "rssi": adv.rssi,
                                 "mfr": {hex(k): v.hex() for k, v in adv.manufacturer_data.items()}}
        if 0x6DB3 in adv.manufacturer_data:
            found[dev.address] = (dev, adv)

    async with BleakScanner(cb):
        await asyncio.sleep(scan_time)
    for addr, (dev, adv) in found.items():
        if uuid and addr.upper() != uuid.upper():
            continue
        md = adv.manufacturer_data[0x6DB3]
        if not EXPECTED_MAC:
            continue                                         # no E87_MAC set: touch nothing
        if EXPECTED_MAC not in md and EXPECTED_MAC[::-1] not in md:
            continue                                         # not OUR watch
        return dev
    return None


async def run(args, rep):
    from bleak import BleakClient
    dev = await find_target(args.uuid, args.scan_time)
    if dev is None:
        rep["error"] = "E87 with E87_MAC in its 0x6DB3 data not found (is E87_MAC set?)"
        rep["seen"] = {k: (len(v) if k == "_all_devices" else v) for k, v in SEEN.items()}
        return 2
    guard = Guard(allow_bootstrap=args.bootstrap)
    rep["target"] = {"address": dev.address, "seen": {k: v for k, v in SEEN.items() if k != "_all_devices"}}
    client = None
    for attempt in range(3):
        rep["stage"] = f"connect#{attempt + 1}"
        try:
            client = BleakClient(dev.address, timeout=30.0)
            await client.connect()
            break
        except Exception as e:
            rep.setdefault("connect_errors", []).append(f"{type(e).__name__}: {e}")
            client = None
            await asyncio.sleep(3)
    if client is None:
        rep["error"] = "could not connect"
        return 7
    rep["stage"] = "connected"
    async with client as c:
        rep["mtu"] = c.mtu_size
        s = Session(c, guard)
        await s.start()
        rep["stage"] = "auth"
        rep["auth"] = await s.auth()
        if not rep["auth"].get("ok"):
            return 3
        if args.bootstrap:
            await s.bootstrap()
            rep["bootstrap"] = True
        rep["stage"] = "test_mode"
        ack = await s.qix_cmd(0, 0xA0, b"\x01", None, 5.0)       # any frame = reply (as qix-ble)
        rep["test_mode_reply"] = f"{ack[1]:02x}:{ack[2].hex()}" if ack else None
        try:
            rep["stage"] = "first_read"
            first = await s.read_chunk(0, min(args.chunk, 256))
            if first is None:
                rep["error"] = "TEST_GET_FLASH: no 0xAA reply" + \
                    ("" if args.bootstrap else " (try --bootstrap)")
                return 4
            rep["stage"] = "reading"
            ranges = [(0, 0x1000)] if args.phase == "probe" else [(0, FLASH_SIZE)]
            passes = ["P"] if args.phase == "probe" else ["A", "B"]
            for p in passes:
                path = os.path.join(args.outdir, f"e87-1638-flash-{p}.bin")
                start = os.path.getsize(path) if os.path.exists(path) else 0
                with open(path, "ab") as fh:
                    for lo, hi in ranges:
                        addr = max(lo, start)
                        while addr < hi:
                            ln = min(args.chunk, hi - addr)
                            data = await s.read_chunk(addr, ln)
                            if data is None:
                                rep["error"] = f"pass {p}: no reply at 0x{addr:06X}"
                                return 5
                            if len(data) != ln:
                                rep.setdefault("len_mismatch", []).append([hex(addr), ln, len(data)])
                                if len(rep["len_mismatch"]) > 3:
                                    rep["error"] = "reply length != requested, stop for analysis"
                                    return 6
                            fh.write(data[:ln].ljust(ln, b"\x00") if len(data) >= ln else data)
                            fh.flush()
                            addr += ln
                            if addr % 0x10000 == 0:
                                print(f"pass {p}: 0x{addr:06X}/0x{hi:06X}", flush=True)
                rep[f"pass_{p}"] = analyze(open(path, "rb").read())
            if args.phase == "full":
                rep["passes_identical"] = rep["pass_A"]["sha256"] == rep["pass_B"]["sha256"]
        finally:
            try:
                await s.qix_cmd(0, 0xA6, b"", None, 2.0)          # TEST_CLOSE
            except Exception:
                pass
            rep["rx_sample"] = s.rx_sample
            rep["rx_log"] = s.rx_log
            rep["tx"] = guard.tx_log
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--phase", choices=["probe", "full"], required=True)
    ap.add_argument("--bootstrap", action="store_true")
    ap.add_argument("--uuid", default=os.environ.get("E87_UUID"))
    ap.add_argument("--scan-time", type=float, default=25.0)
    ap.add_argument("--chunk", type=int, default=256)
    ap.add_argument("--outdir", default=".")
    ap.add_argument("--analyze", metavar="BIN", help="offline: analyze a dump file, no BLE")
    args = ap.parse_args(argv)
    if args.analyze:
        print(json.dumps(analyze(open(args.analyze, "rb").read()), indent=2))
        return 0
    if not 0 < args.chunk <= MAX_CHUNK:
        ap.error("chunk must be 1..512")
    if not _approved():
        print("REFUSED: set E87_OWNER_APPROVED=<today, YYYY-MM-DD> only after the owner's "
              "explicit approval of this exact phase.", file=sys.stderr)
        return 10
    rep = {"tool": "e87_flash_reader", "version": "0.1", "phase": args.phase,
           "bootstrap": args.bootstrap, "started": _dt.datetime.now().isoformat()}
    try:
        rc = asyncio.run(run(args, rep))
    except Exception as e:
        rep["error"] = f"{type(e).__name__}: {e}"
        rc = 9
    rep["finished"] = _dt.datetime.now().isoformat()
    rep["next_step"] = "Power the watch OFF and ON now (clears TEST_MODE)."
    with open(os.path.join(args.outdir, f"flash-reader-{args.phase}.json"), "w") as f:
        json.dump(rep, f, indent=2)
    print(json.dumps({k: v for k, v in rep.items() if k != "tx"}, indent=2))
    return rc


if __name__ == "__main__":
    sys.exit(main())
