#!/usr/bin/env python3
"""Turn card pictures into RGB565 frames for the BP26 Solana OS pkcard app.

    python convert.py            # contain each picture on a black 320x240 panel
    python convert.py --crop     # fill the panel (trims edges)

Writes COPY_THESE_TO_SD_CARD/pkcard/ (copy the pkcard/ folder onto the microSD
root as /pkcard/) and previews/.

Panel: 320 wide x 240 tall, RGB565 little-endian, 153,600 bytes per card.
Layout matches the kit's PKIX index + c/HH/LL slots, but colour LCD frames
instead of 6-colour e-paper bins.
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


def fit(img: Image.Image, crop: bool) -> Image.Image:
    img = img.convert("RGB")
    # Portrait cards on a landscape panel: keep upright, letterbox left/right.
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
    cum = struct.pack(f"<{count}I", *range(1, count + 1))  # equal weights
    path.write_bytes(
        struct.pack("<4sHIIII", b"PKIX", 2, FRAME_BYTES, count, count, zlib.crc32(cum) & 0xFFFFFFFF)
        + cum
    )


def main() -> None:
    crop = "--crop" in sys.argv[1:]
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
            img = fit(Image.open(f), crop)
        except Exception as e:
            print(f"skipped {f.name}: {e}")
            continue
        frame = to_rgb565(img)
        assert len(frame) == FRAME_BYTES
        slot = sd / "c" / f"{n >> 8:02x}"
        slot.mkdir(parents=True, exist_ok=True)
        (slot / f"{n & 255:02x}.rgb565").write_bytes(frame)
        img.save(pv / f"{n:03d}_{f.stem}.png")
        print(f"card {n}: {f.name}")
        n += 1

    if not n:
        sys.exit("No picture could be converted.")
    write_index(sd / "index.bin", n)
    print(
        f"\n{n} card(s) ready. Copy the pkcard/ folder onto the microSD root "
        f"(FAT32) so the badge sees /sdcard/pkcard/."
    )


if __name__ == "__main__":
    main()
