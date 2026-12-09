"""Tests for tools/check_nds.py: the verdicts that gate an upload."""

from __future__ import annotations

import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

import check_nds  # noqa: E402

GAME = {
    "id": "YDQP",
    "region": "Europe",
    "rom": "dq9.nds",
    "rom_size": 0x1000,
    "sha1": "europe",
    "releases": [
        {"id": "YDQP", "name": "Europe", "sha1": "europe"},
        {"id": "YDQE", "name": "USA", "sha1": "usa"},
    ],
}


def make_rom(code: bytes = b"YDQP", size: int = 0x1000) -> bytes:
    data = bytearray(size)
    data[0:12] = b"DRAGONQUEST9"
    data[12:16] = code
    data[0x1E] = 0
    struct.pack_into("<H", data, check_nds.CHECKSUM_OFFSET,
                     check_nds.crc16(bytes(data[:check_nds.CHECKSUM_OFFSET])))
    return bytes(data)


class ReadIdentityTest(unittest.TestCase):
    def test_reads_the_header_fields(self):
        identity = check_nds.read_identity(make_rom())
        self.assertEqual(identity["title"], "DRAGONQUEST9")
        self.assertEqual(identity["code"], "YDQP")
        self.assertEqual(identity["revision"], 0)
        self.assertEqual(identity["size"], 0x1000)
        self.assertTrue(identity["header_ok"])

    def test_detects_a_bad_header_checksum(self):
        data = bytearray(make_rom())
        data[0x100] ^= 0xFF
        self.assertFalse(check_nds.read_identity(bytes(data))["header_ok"])


class VerdictTest(unittest.TestCase):
    def test_accepts_the_expected_dump(self):
        identity = check_nds.read_identity(make_rom())
        identity["sha1"] = "europe"
        code, message = check_nds.verdict(identity, GAME)
        self.assertEqual(code, 0)
        self.assertIn("dq9.nds", message)

    def test_rejects_a_known_other_release(self):
        identity = check_nds.read_identity(make_rom(b"YDQE"))
        identity["sha1"] = "usa"
        code, message = check_nds.verdict(identity, GAME)
        self.assertEqual(code, 1)
        self.assertIn("USA", message)

    def test_rejects_another_game(self):
        identity = check_nds.read_identity(make_rom(b"B2JJ"))
        code, message = check_nds.verdict(identity, GAME)
        self.assertEqual(code, 2)
        self.assertIn("Not Dragon Quest IX", message)

    def test_rejects_a_trimmed_europe_dump(self):
        identity = check_nds.read_identity(make_rom(size=0x800))
        code, message = check_nds.verdict(identity, GAME)
        self.assertEqual(code, 1)
        self.assertIn("trimmed", message)

    def test_rejects_an_unknown_europe_revision(self):
        identity = check_nds.read_identity(make_rom())
        code, message = check_nds.verdict(identity, GAME)
        self.assertEqual(code, 1)
        self.assertIn("not the known dump", message)


class MainTest(unittest.TestCase):
    def test_exit_status_follows_the_worst_file(self):
        import tempfile

        with tempfile.TemporaryDirectory() as tmp:
            good = Path(tmp, "eu.nds")
            good.write_bytes(make_rom())
            other = Path(tmp, "joker.nds")
            other.write_bytes(make_rom(b"B2JJ"))
            self.assertEqual(check_nds.main([str(other)]), 2)
            self.assertEqual(check_nds.main([str(good)]), 1)


if __name__ == "__main__":
    unittest.main()
