# pkcard convert (BP26 LCD)

Converts card images to **320×240 RGB565** frames + a PKIX `index.bin` for the
Solana OS **PK Card** app.

```bash
pip install pillow
mkdir -p PUT_IMAGES_HERE
# drop jpg/png into PUT_IMAGES_HERE/
python3 convert.py          # letterbox on black
python3 convert.py --crop   # fill / crop
```

Copy `COPY_THESE_TO_SD_CARD/pkcard/` onto the microSD root so the badge has
`/sdcard/pkcard/index.bin` and `/sdcard/pkcard/c/HH/LL.rgb565`.

Or drop a few `.png` files directly under `/sdcard/pkcard/` (or a subfolder
other than `c/`) — the app scans them if no index is present.

Artwork is not shipped in git; use your own images (e.g. pokemontcg.io hi-res
samples for personal testing).
