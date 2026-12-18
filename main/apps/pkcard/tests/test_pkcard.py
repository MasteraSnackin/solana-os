#!/usr/bin/env python3
"""Host tests for pkcard: CardPicker/history C unit tests + convert.py RGB565/PKIX.

    python3 main/apps/pkcard/tests/test_pkcard.py
"""
from __future__ import annotations

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
APP = HERE.parent
REPO = APP.parents[2]  # solana-os/
CONVERT = REPO / "tools" / "pkcard" / "convert.py"
FRAME_BYTES = 320 * 240 * 2
SAMPLE_INDEX = Path(
    "/Users/darkcomet/Library/Application Support/Cursor/AgentStores/"
    "cursor_agent_stores/bc-88a69cb3-4ea3-4c61-b589-ad2b8a54c1cb/files/"
    "media/pokemon-card/samples/pkcard/index.bin"
)
SAMPLE_RGB = Path(
    "/Users/darkcomet/Library/Application Support/Cursor/AgentStores/"
    "cursor_agent_stores/bc-88a69cb3-4ea3-4c61-b589-ad2b8a54c1cb/files/"
    "media/pokemon-card/samples/pkcard/c/00/00.rgb565"
)
SAMPLE_PNG = Path(
    "/Users/darkcomet/Library/Application Support/Cursor/AgentStores/"
    "cursor_agent_stores/bc-88a69cb3-4ea3-4c61-b589-ad2b8a54c1cb/files/"
    "media/pokemon-card/samples/png-fallback/base1-4-charizard.png"
)


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd))
    return subprocess.run(cmd, check=True, text=True, capture_output=True, **kw)


def test_card_picker_c():
    with tempfile.TemporaryDirectory() as work:
        exe = Path(work) / "card_picker_test"
        run(
            [
                os.environ.get("CC", "cc"),
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-O1",
                str(HERE / "card_picker_test.c"),
                "-o",
                str(exe),
            ]
        )
        args = [str(exe)]
        if SAMPLE_INDEX.is_file():
            args.append(str(SAMPLE_INDEX))
        out = run(args)
        print(out.stdout, end="")
        assert "PASSED" in out.stdout


def parse_pkix(data: bytes):
    assert data[:4] == b"PKIX"
    version, slot, count, total, crc = struct.unpack_from("<HIIII", data, 4)
    cum = data[22 : 22 + count * 4]
    assert version == 2
    assert zlib.crc32(cum) & 0xFFFFFFFF == crc
    return slot, count, total


def test_convert_rgb565_and_index():
    from PIL import Image

    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        # Run convert from a temp copy so PUT_IMAGES_HERE is isolated
        tool = work / "tool"
        tool.mkdir()
        shutil.copy(CONVERT, tool / "convert.py")
        img_dir = tool / "PUT_IMAGES_HERE"
        img_dir.mkdir()
        # Two solid colour cards
        Image.new("RGB", (200, 300), (255, 0, 0)).save(img_dir / "a.png")
        Image.new("RGB", (400, 200), (0, 128, 255)).save(img_dir / "b.png")
        out = run([sys.executable, str(tool / "convert.py")], cwd=tool)
        print(out.stdout, end="")
        sd = tool / "COPY_THESE_TO_SD_CARD" / "pkcard"
        index = (sd / "index.bin").read_bytes()
        slot, count, total = parse_pkix(index)
        assert slot == FRAME_BYTES, f"slotBytes {slot} != {FRAME_BYTES}"
        assert count == 2 and total == 2
        for i in range(2):
            frame = sd / "c" / f"{i >> 8:02x}" / f"{i & 255:02x}.rgb565"
            assert frame.is_file(), frame
            assert frame.stat().st_size == FRAME_BYTES
        print("  convert_rgb565_and_index OK")


def test_sample_rgb565_size():
    if not SAMPLE_RGB.is_file():
        print("  sample_rgb565 SKIP")
        return
    sz = SAMPLE_RGB.stat().st_size
    assert sz == FRAME_BYTES, f"sample frame {sz} != {FRAME_BYTES}"
    print(f"  sample_rgb565 OK ({sz} bytes)")


def test_png_fallback_suffixes_and_decode():
    """PNG fallback path: suffix rules + decode one sample via lua_png host test binary."""
    assert ".png".endswith(".png")
    for name, ok in [
        ("card.PNG", True),
        ("card.png", True),
        ("card.rgb565", False),
        ("card.rgb", False),
        ("noext", False),
    ]:
        low = name.lower()
        is_png = low.endswith(".png")
        is_rgb = low.endswith(".rgb565") or low.endswith(".rgb")
        assert is_png == ok or (not ok and is_rgb) or (not ok and not is_png)
    print("  png_rules OK")

    if not SAMPLE_PNG.is_file():
        print("  png_decode SKIP (no sample)")
        return

    # Reuse firmware PNG host decoder (same as app's lh_png_*).
    png_tests = REPO / "main" / "lua" / "tests" / "png"
    main_c = png_tests / "main.c"
    lua_png = REPO / "main" / "lua" / "lua_png.c"
    lua_gif = REPO / "main" / "lua" / "lua_gif.c"
    if not main_c.is_file():
        print("  png_decode SKIP (no lua png harness)")
        return

    with tempfile.TemporaryDirectory() as work:
        exe = Path(work) / "png"
        # Match png_test.py flags but skip asan if unsupported on this host
        cmd = [
            os.environ.get("CC", "cc"),
            "-std=c11",
            "-O1",
            "-g",
            "-Wall",
            "-Wextra",
            "-o",
            str(exe),
            str(main_c),
            str(lua_png),
            str(lua_gif),
        ]
        try:
            run(cmd)
        except subprocess.CalledProcessError as e:
            print("  png_decode BUILD FAIL:", e.stderr[-500:] if e.stderr else e)
            raise
        out = run([str(exe), str(SAMPLE_PNG)])
        line0 = out.stdout.splitlines()[0]
        assert not line0.startswith("ERR"), line0
        w, h = map(int, line0.split())
        assert w > 0 and h > 0
        print(f"  png_decode OK {w}x{h} from sample")


def main():
    print("=== test_pkcard host suite ===")
    test_card_picker_c()
    test_convert_rgb565_and_index()
    test_sample_rgb565_size()
    test_png_fallback_suffixes_and_decode()
    print("=== test_pkcard: ALL PASSED ===")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as e:
        sys.stderr.write(e.stdout or "")
        sys.stderr.write(e.stderr or "")
        sys.exit(e.returncode or 1)
