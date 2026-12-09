#!/usr/bin/env python3
"""Check a .nds dump before uploading it as the build's ROM asset.

    python3 tools/check_nds.py dq9.nds [more.nds ...]

Reads the header and hashes the file, then compares it with game.toml: only
the Europe dump ([game]) can generate the banks. Needs no ndspy, so it runs
on any Python 3.11+.

Exit status: 0 the Europe dump the build needs, 1 a known DQ9 dump that
cannot build, 2 not Dragon Quest IX.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GAME_TOML = ROOT / "game.toml"

HEADER_SIZE = 0x200
CHECKSUM_OFFSET = 0x15E


def crc16(data: bytes, crc: int = 0xFFFF) -> int:
    """The header checksum ndspy reads (CRC-16, reflected, poly 0xA001)."""
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def load_game(path: Path = GAME_TOML) -> dict:
    with path.open("rb") as handle:
        return tomllib.load(handle)["game"]


def read_identity(data: bytes) -> dict:
    """The fields that name a dump, plus its size and SHA-1."""
    return {
        "title": data[0:12].rstrip(b"\0").decode("ascii", "replace"),
        "code": data[12:16].decode("ascii", "replace"),
        "revision": data[0x1E],
        "size": len(data),
        "sha1": hashlib.sha1(data).hexdigest(),
        "header_ok": len(data) >= HEADER_SIZE
        and struct.unpack_from("<H", data, CHECKSUM_OFFSET)[0]
        == crc16(data[:CHECKSUM_OFFSET]),
    }


def verdict(identity: dict, game: dict) -> tuple[int, str]:
    """0 when the build can use the dump, 1 for another DQ9 dump, 2 for
    anything else, with the sentence to print."""
    expected_sha1 = game["sha1"]
    expected_size = game["rom_size"]
    releases = {release["id"]: release for release in game.get("releases", [])}

    if identity["sha1"] == expected_sha1:
        return 0, (
            f"OK: this is the {game['region']} dump the build needs. "
            f"Upload it as the release asset {game['rom']}."
        )

    known = releases.get(identity["code"])
    if known is not None:
        if identity["sha1"] == known["sha1"]:
            return 1, (
                f"This is the {known['name']} dump ({known['id']}). It plays, "
                f"but the banks come from the {game['region']} dump "
                f"({game['id']}), so it cannot build."
            )
        return 1, (
            f"{known['name']} header ({known['id']}), but SHA-1 "
            f"{identity['sha1']} is not the known dump {known['sha1']}: "
            "another revision, a trimmed dump or a modified file."
        )

    if identity["code"] != game["id"]:
        return 2, (
            f"Not Dragon Quest IX: the header says {identity['title']!r} "
            f"({identity['code']})."
        )

    if identity["size"] != expected_size:
        return 1, (
            f"Europe header, but {identity['size']} bytes: the dump is "
            f"trimmed or incomplete (expected {expected_size})."
        )
    return 1, (
        f"Europe header, but SHA-1 {identity['sha1']} is not the expected "
        f"{expected_sha1}: another revision or a modified dump."
    )


def describe(path: Path, identity: dict) -> None:
    print(f"{path}")
    print(f"  size      {identity['size']} bytes")
    print(f"  title     {identity['title']}")
    print(f"  game code {identity['code']}")
    print(f"  revision  {identity['revision']}")
    print(f"  SHA-1     {identity['sha1']}")
    print(f"  header    {'OK' if identity['header_ok'] else 'BAD CHECKSUM'}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("roms", nargs="+", type=Path, help=".nds file to check")
    args = parser.parse_args(argv)

    game = load_game()
    status = 0
    for path in args.roms:
        try:
            data = path.read_bytes()
        except OSError as exc:
            print(f"{path}: {exc}", file=sys.stderr)
            status = max(status, 2)
            continue
        if len(data) < HEADER_SIZE:
            print(f"{path}: {len(data)} bytes, too small for a DS ROM",
                  file=sys.stderr)
            status = max(status, 2)
            continue
        identity = read_identity(data)
        describe(path, identity)
        code, message = verdict(identity, game)
        print(f"  -> {message}")
        status = max(status, code)
    return status


if __name__ == "__main__":
    raise SystemExit(main())
