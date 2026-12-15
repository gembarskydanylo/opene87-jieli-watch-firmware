"""Offline tests for e87_flash_reader (no Bluetooth). Run: python3 -m pytest -q tests"""
import asyncio
import os
import struct
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import e87_flash_reader as R  # noqa: E402

REF = os.path.join(os.environ.get("RESEARCH", ""), "firmware", "dump_E87.bin")  # optional: research repo checkout


def q(cmd, pl=b"", flags=0):
    return R.qix_encode(flags, cmd, pl)


def test_frame_roundtrip_matches_known_zrun_frame():
    assert R.qix_encode(0x0B, 0xC6, b"\x01") == bytes.fromhex("9ed30bc6010001")
    assert R.qix_decode(bytes.fromhex("9ed30bc6010001")) == (0x0B, 0xC6, b"\x01")


def test_stream_reassembly_fragments_and_garbage():
    f1, f2 = q(0xAA, bytes(range(200))), q(0xA0, b"\x01")
    s, out = R.QixStream(), []
    blob = b"\x00\x11" + f1 + f2
    for i in range(0, len(blob), 20):
        out += s.feed(blob[i:i + 20])
    assert [f[1] for f in out] == [0xAA, 0xA0] and out[0][2] == bytes(range(200))


@pytest.mark.parametrize("cmd,pl", [
    (0xA5, b""), (0xA7, b""), (0xA8, b""), (0xC0, b"\x00"), (0x62, b""),
    (0xA9, struct.pack("<II", 0, 256)), (0xAE, struct.pack("<II", 0, 256)),
    (0xA0, b"\x00"), (0xC6, b"\x02"),
])
def test_guard_blocks_dangerous(cmd, pl):
    g = R.Guard(allow_bootstrap=True)
    with pytest.raises(R.Blocked):
        g.check(R.FD02, q(cmd, pl))


def test_guard_flash_read_bounds():
    g = R.Guard()
    g.check(R.FD02, q(0xAA, struct.pack("<II", 0x3FFF00, 0x100)))
    for addr, ln in [(0x3FFF01, 0x100), (0, 0), (0, 513), (0x400000, 1)]:
        with pytest.raises(R.Blocked):
            g.check(R.FD02, q(0xAA, struct.pack("<II", addr, ln)))


def test_guard_bootstrap_frames_need_flag():
    for data in (q(0x29, b"\x80", 0x0B), R.COMMUNITY_TRIGGER):
        with pytest.raises(R.Blocked):
            R.Guard().check(R.FD02, data)
        R.Guard(allow_bootstrap=True).check(R.FD02, data)
    with pytest.raises(R.Blocked):
        R.Guard().check(R.AE01, R.RCSP_BOOTSTRAP)


def test_guard_other_chars_and_rcsp():
    g = R.Guard(allow_bootstrap=True)
    with pytest.raises(R.Blocked):
        g.check("0000ae03-0000-1000-8000-00805f9b34fb", b"\x00")
    with pytest.raises(R.Blocked):  # RCSP OTA-ish command
        g.check(R.AE01, R.rcsp_encode(0xC0, 0xE3, b"\x00"))
    g.check(R.AE01, b"\x00" + bytes(16))
    g.check(R.AE01, R.AUTH_STEP3)


class FakeClient:
    """Simulates a stock E87 that answers TEST_GET_FLASH from a byte image."""

    def __init__(self, image):
        self.image, self.cb, self.writes = image, {}, []

    async def start_notify(self, ch, cb):
        self.cb[ch] = cb

    async def write_gatt_char(self, ch, data, response=False):
        self.writes.append((ch, bytes(data)))
        fr = R.qix_decode(bytes(data)) if ch == R.FD02 else None
        if fr and fr[1] == 0xAA:
            a, n = struct.unpack("<II", fr[2])
            out = q(0xAA, self.image[a:a + n])
            for i in range(0, len(out), 180):            # fragment like BLE
                self.cb[R.FD01](None, bytearray(out[i:i + 180]))


def test_session_reads_chunks_from_fake_device():
    img = os.urandom(0x2000)
    c = FakeClient(img)

    async def go():
        s = R.Session(c, R.Guard())
        await s.start()
        buf = b""
        for a in range(0, 0x2000, 256):
            buf += await s.read_chunk(a, 256)
        return buf

    assert asyncio.run(go()) == img
    assert all(R.qix_decode(w[1])[1] == 0xAA for w in c.writes)


def test_refuses_without_approval(monkeypatch, capsys):
    monkeypatch.delenv("E87_OWNER_APPROVED", raising=False)
    assert R.main(["--phase", "probe"]) == 10
    monkeypatch.setenv("E87_OWNER_APPROVED", "2000-01-01")
    assert R.main(["--phase", "probe"]) == 10


@pytest.mark.skipif(not os.path.exists(REF), reason="reference dump missing")
def test_analyze_reference_dump_structure():
    a = R.analyze(open(REF, "rb").read())
    assert a["size"] == 0x400000 and a["header_59febf9f"] and a["chip_name"] == "AC707N"
    assert a["str_uboot.boot"] and a["our_mac_offsets"] == []   # foreign unit: not our MAC
