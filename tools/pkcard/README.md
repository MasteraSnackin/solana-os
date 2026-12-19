# pkcard convert (BP26 LCD)

Converts card images to **320×240 landscape RGB565** frames + a PKIX v2
`index.bin` for the Solana OS **PK Card** app.

Default: rotate portrait art 90° CCW, then **crop-fill** so the card is
full-bleed on the landscape badge panel.

```bash
pip install pillow
# drop jpg/png/webp/bmp into PUT_IMAGES_HERE/
python3 convert.py              # landscape full-bleed (default)
python3 convert.py --contain    # letterbox after rotate
python3 convert.py --upright    # keep upright, letterbox on 320×240
```

Copy `COPY_THESE_TO_SD_CARD/pkcard/` onto the microSD root so the badge has
`/sdcard/pkcard/index.bin` and `/sdcard/pkcard/c/HH/LL.rgb565`
(153600 bytes each, little-endian RGB565).

USB copy (no card reader), from the repo root, badge console up:

```bash
python3 tools/sd_put.py --port /dev/cu.usbserial-10 \
  tools/pkcard/COPY_THESE_TO_SD_CARD/pkcard/index.bin pkcard/index.bin
python3 tools/sd_put.py --port /dev/cu.usbserial-10 \
  tools/pkcard/COPY_THESE_TO_SD_CARD/pkcard/c/00/00.rgb565 pkcard/c/00/00.rgb565
```

Port may also be `/dev/cu.usbserial-110`. Repeat for each `c/HH/LL.rgb565`.

If `index.bin` is missing, the app scans `/sdcard/pkcard/` for `.png` /
`.rgb565` (skips the `c/` tree) and rotates/fills PNGs the same way.
On-device JPEG is not decoded; convert those files first.

Launcher: **PK Card**. Console: `open pkcard`.
SELECT = next weighted card, LEFT/RIGHT = history, BACK = launcher.

Host tests: `python3 main/apps/pkcard/tests/test_pkcard.py`

Artwork is not shipped in git. Use images you have the right to display.
