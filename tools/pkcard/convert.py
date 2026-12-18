#!/usr/bin/env python3
"""Turn card pictures into RGB565 frames for the BP26 Solana OS pkcard app.

Badge panel is landscape 320×240. Default: rotate portrait art to landscape,
then crop-fill so the card is full-bleed on the LCD.

    python convert.py              # landscape full-bleed (default)
    python convert.py --contain    # letterbox after rotate (no crop)
    python convert.py --upright    # keep portrait upright, letterbox on 320×240

Writes COPY_THESE_TO_SD_CARD/pkcard/ (copy pkcard/ onto the microSD root) and
previews/.

Panel: 320 wide × 240 tall, RGB565 little-endian, 153,600 bytes per card.
"""
from __future__ import annotations

import struct
import sys
import zlib
from pathlib import Path

from PIL import Image

W, H = 320, 240
FRAME_BYTES = W * H * 2
HERE = Path(__file__).resolve().parent


def to_landscape(img: Image.Image) -> Image.Image:
    """Portrait (taller than wide) → rotate 90° CCW so the long edge is horizontal."""
    img = img.convert("RGB")
    if img.height > img.width:
        img = img.rotate(90, expand=True)  # CCW; card top ends up on the left
    return img


def fit(img: Image.Image, *, contain: bool, upright: bool) -> Image.Image:
    img = img.convert("RGB")
    if not upright:
        img = to_landscape(img)
    crop = not contain
    s = (max if crop else min)(W / img.width, H / img.height)
    r = img.resize((round(img.width * s), round(img.height * s)), Image.LANCZOS)
    if crop:
        l, t = (r.width - W) // 2, (r.height - H) // 2
        return r.crop((l, t, l + W, t + H))
    canvas = Image.new("RGB", (W, H), (0, 0, 0))
    canvas.paste(r, ((W - r.width) // 2, (H - r.height) // 2))
    return canvas


def to_rgb565(img: Image.Image) -> bytes:
    px = img.load()
    out = bytearray(FRAME_BYTES)
    i = 0
    for y in range(H):
        for x in range(W):
            r, g, b = px[x, y]
            v = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            out[i] = v & 0xFF
            out[i + 1] = (v >> 8) & 0xFF
            i += 2
    return bytes(out)


def write_index(path: Path, count: int) -> None:
    cum = struct.pack(f"<{count}I", *range(1, count + 1))
    path.write_bytes(
        struct.pack("<4sHIIII", b"PKIX", 2, FRAME_BYTES, count, count, zlib.crc32(cum) & 0xFFFFFFFF)
        + cum
    )


def main() -> None:
    argv = sys.argv[1:]
    contain = "--contain" in argv
    upright = "--upright" in argv
    # --crop kept as alias for default full-bleed (no-op now that fill is default)
    src = HERE / "PUT_IMAGES_HERE"
    src.mkdir(exist_ok=True)
    files = sorted(
        f
        for f in src.iterdir()
        if f.suffix.lower() in {".jpg", ".jpeg", ".png", ".webp", ".bmp"}
    )
    if not files:
        sys.exit("Put some pictures in the PUT_IMAGES_HERE folder first.")
    if len(files) > 65536:
        sys.exit("Too many pictures (max 65536).")

    sd = HERE / "COPY_THESE_TO_SD_CARD" / "pkcard"
    pv = HERE / "previews"
    for d in (sd, pv):
        d.mkdir(parents=True, exist_ok=True)
        for f in d.rglob("*"):
            if f.is_file():
                f.unlink()

    n = 0
    for f in files:
        try:
            img = fit(Image.open(f), contain=contain, upright=upright)
        except Exception as e:
            print(f"skipped {f.name}: {e}")
            continue
        frame = to_rgb565(img)
        assert len(frame) == FRAME_BYTES
        assert img.size == (W, H)
        slot = sd / "c" / f"{n >> 8:02x}"
        slot.mkdir(parents=True, exist_ok=True)
        (slot / f"{n & 255:02x}.rgb565").write_bytes(frame)
        img.save(pv / f"{n:03d}_{f.stem}.png")
        print(f"card {n}: {f.name} -> {W}x{H} landscape")
        n += 1

    if not n:
        sys.exit("No picture could be converted.")
    write_index(sd / "index.bin", n)
    mode = "upright letterbox" if upright else ("landscape letterbox" if contain else "landscape full-bleed")
    print(
        f"\n{n} card(s) ready ({mode}). Copy the pkcard/ folder onto the microSD root "
        f"(FAT32) so the badge sees /sdcard/pkcard/."
    )


if __name__ == "__main__":
    main()
