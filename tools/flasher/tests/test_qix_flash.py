"""Offline tests for e87_qix_flash (fake watch, no Bluetooth)."""
import asyncio, os, struct, sys, binascii
import pytest
sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import e87_flash_reader as R  # noqa
import e87_qix_flash as F  # noqa

LAB = os.path.expanduser("~/OpenE87-Watch/OpenE87-Watch-OS/TEST-004.2/build/package/DO-NOT-FLASH-opene87-e87-LAB.ufw")


def mkufw(n=5000):
    body = os.urandom(n) + b"JLUFW" + os.urandom(100)
    hdr = bytearray(27); hdr[0:3] = b"\xbc\xaf\x01"
    hdr[13:17] = len(body).to_bytes(4, "little")
    hdr[25:27] = (binascii.crc_hqx(body, 0xFFFF) & 0xFFFF).to_bytes(2, "little")
    return bytes(hdr) + body


def test_wrapper_validation_and_real_lab_image():
    F.validate_wrapper(mkufw())
    bad = bytearray(mkufw()); bad[40] ^= 1
    with pytest.raises(ValueError):
        F.validate_wrapper(bytes(bad))
    if os.path.exists(LAB):
        F.validate_wrapper(open(LAB, "rb").read())


def test_guard_only_this_file():
    u = mkufw(); g = F.FlashGuard(u); p = u[27:]
    g.check(R.FD02, R.qix_encode(5, 0xC0, u[:27]))
    g.check(R.FD02, R.qix_encode(5, 0xC2, struct.pack("<II", 1024, 1024) + p[1024:2048]))
    bad = [R.qix_encode(5, 0xC0, bytes(27)),
           R.qix_encode(5, 0xC2, struct.pack("<II", 1024, 0) + p[1:1025]),
           R.qix_encode(5, 0xC2, struct.pack("<II", 2048, 0) + p[:2048]),
           R.qix_encode(0, 0xA0, b"\x01"), R.qix_encode(0, 0xA5, b""),
           R.qix_encode(0, 0xAA, struct.pack("<II", 0, 16))]
    for d in bad:
        with pytest.raises(R.Blocked):
            g.check(R.FD02, d)
    with pytest.raises(R.Blocked):
        g.check(R.AE01, R.rcsp_encode(0xC0, 0xE2, b"\x01\x00"))


class FakeWatch:
    def __init__(self, ufw, drop_at=None):
        self.p = ufw[27:]; self.cb = {}; self.got = bytearray(len(self.p)); self.drop_at = drop_at
        self.off = 0; self.c0 = 0

    async def start_notify(self, ch, cb): self.cb[ch] = cb

    def reply(self, cmd, pl):
        self.cb[R.FD01](None, bytearray(R.qix_encode(0x09, cmd, pl)))

    async def write_gatt_char(self, ch, data, response=False):
        fl, cmd, pl = R.qix_decode(bytes(data))
        if cmd == 0xC0:
            self.c0 += 1; self.reply(0xC1, struct.pack(">BII", 1, 4096, 0))
        elif cmd == 0xC2:
            size, off = struct.unpack("<II", pl[:8])
            if self.drop_at is not None and off == self.drop_at:
                self.drop_at = None
                raise OSError("link lost")
            self.got[off:off + size] = pl[8:]
            if off + size >= len(self.p):
                self.reply(0xC5, b"\x00")
            else:
                self.reply(0xC3, struct.pack("<BI", 0, off + size))


def run_transfer(ufw, fw):
    rep = {}
    g = F.FlashGuard(ufw)

    async def go():
        f = F.Flasher(fw, g, rep)
        await f.s.start()
        r = await f.send(0xC0, g.header, (0xC1,), 2)
        st, allow, off = struct.unpack(">BII", r[2][:9])
        total = len(g.payload)
        while off < total:
            size = min(allow, F.MAX_CHUNK, total - off)
            try:
                r = await f.send(0xC2, struct.pack("<II", size, off) + g.payload[off:off + size], (0xC3, 0xC5), 2)
            except OSError:
                continue
            if r[1] == 0xC5:
                return r
            off = struct.unpack("<BI", r[2][:5])[1]
    return asyncio.run(go())


def test_transfer_end_to_end_and_resume_without_new_c0():
    u = mkufw(10000)
    fw = FakeWatch(u, drop_at=4096)
    r = run_transfer(u, fw)
    assert r[1] == 0xC5 and r[2] == b"\x00"
    assert bytes(fw.got) == u[27:] and fw.c0 == 1


def test_refusals(monkeypatch, tmp_path):
    p = tmp_path / "x.ufw"; u = mkufw(); p.write_bytes(u)
    assert F.main([str(p), "--sha256", "00" * 32]) == 11
    import hashlib
    monkeypatch.delenv("E87_OWNER_FLASH_APPROVED", raising=False)
    assert F.main([str(p), "--sha256", hashlib.sha256(u).hexdigest()]) == 10
