#!/usr/bin/env python3
"""Pack user-owned MAME ROM sets into Solana OS Arcade .pak files.

Does not redistribute ROMs. You supply a complete romset directory; this
script only concatenates the expected files with a small header so the
badge can detect packs under /sdcard/arcade/.

Pak format (little-endian):
  magic[8]   = b'SOLARCAD'
  version    = u16 (1)
  game_id    = u16 (0=galaga, 1=pacman, 2=dkong)
  n_files    = u16
  reserved   = u16 (0)
  then for each file:
    name_len = u8
    name     = bytes (name_len)
    size     = u32
    data     = bytes (size)

Usage:
  python3 tools/arcade/arcade_pack.py pacman /path/to/roms -o pacman.pak
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

MAGIC = b"SOLARCAD"
VERSION = 1

GAMES = {
    "galaga": (
        0,
        [
            "gg1_1b.3p",
            "gg1_2b.3m",
            "gg1_3.2m",
            "gg1_4b.2l",
            "gg1_5b.3f",
            "gg1_7b.2c",
            "gg1_9.4l",
            "gg1_10.4f",
            "gg1_11.4d",
            "prom-1.1d",
            "prom-3.1c",
            "prom-4.2n",
            "prom-5.5n",
        ],
    ),
    "pacman": (
        1,
        [
            "pacman.6e",
            "pacman.6f",
            "pacman.6h",
            "pacman.6j",
            "pacman.5e",
            "pacman.5f",
            "82s126.1m",
            "82s126.3m",
            "82s123.7f",
            "82s126.4a",
        ],
    ),
    "dkong": (
        2,
        [
            "c_5et_g.bin",
            "c_5ct_g.bin",
            "c_5bt_g.bin",
            "c_5at_g.bin",
            "s_3i_b.bin",
            "s_3j_b.bin",
            "v_5h_b.bin",
            "v_3pt.bin",
            "l_4m_b.bin",
            "l_4n_b.bin",
            "l_4r_b.bin",
            "l_4s_b.bin",
            "c-2j.bpr",
            "v-5e.bpr",
            "c-2k.bpr",
        ],
    ),
}


def find_file(romdir: Path, name: str) -> Path | None:
    direct = romdir / name
    if direct.is_file():
        return direct
    # case-insensitive search one level deep
    lower = name.lower()
    for p in romdir.rglob("*"):
        if p.is_file() and p.name.lower() == lower:
            return p
    return None


def build_pak(game: str, romdir: Path, out: Path) -> None:
    if game not in GAMES:
        raise SystemExit(f"unknown game {game!r}; choose {', '.join(GAMES)}")
    game_id, names = GAMES[game]
    blobs: list[tuple[str, bytes]] = []
    missing: list[str] = []
    for name in names:
        path = find_file(romdir, name)
        if not path:
            missing.append(name)
            continue
        blobs.append((name, path.read_bytes()))
    if missing:
        raise SystemExit(
            "missing ROM files (own a lawful set; see tools/arcade/README.md):\n  "
            + "\n  ".join(missing)
        )

    parts = [MAGIC, struct.pack("<HHHH", VERSION, game_id, len(blobs), 0)]
    for name, data in blobs:
        nb = name.encode("ascii")
        if len(nb) > 255:
            raise SystemExit(f"name too long: {name}")
        parts.append(struct.pack("<B", len(nb)))
        parts.append(nb)
        parts.append(struct.pack("<I", len(data)))
        parts.append(data)

    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(b"".join(parts))
    total = sum(len(d) for _, d in blobs)
    print(f"wrote {out} ({len(blobs)} files, {total} bytes payload)")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("game", choices=sorted(GAMES))
    ap.add_argument("romdir", type=Path, help="directory with MAME ROM files you own")
    ap.add_argument("-o", "--output", type=Path, required=True, help="output .pak path")
    args = ap.parse_args()
    if not args.romdir.is_dir():
        raise SystemExit(f"not a directory: {args.romdir}")
    build_pak(args.game, args.romdir, args.output)


if __name__ == "__main__":
    main()
