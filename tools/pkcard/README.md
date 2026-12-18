# pkcard convert (BP26 LCD)

Converts card images to **320×240 landscape RGB565** frames + a PKIX `index.bin`
for the Solana OS **PK Card** app.

Default: rotate portrait art 90° CCW, then **crop-fill** so the card is
full-bleed on the landscape badge panel.

```bash
pip install pillow
mkdir -p PUT_IMAGES_HERE
# drop jpg/png into PUT_IMAGES_HERE/
python3 convert.py              # landscape full-bleed (default)
python3 convert.py --contain    # letterbox after rotate
python3 convert.py --upright    # keep upright, letterbox on 320×240
```

Copy `COPY_THESE_TO_SD_CARD/pkcard/` onto the microSD root so the badge has
`/sdcard/pkcard/index.bin` and `/sdcard/pkcard/c/HH/LL.rgb565`.

Or drop `.png` files under `/sdcard/pkcard/` (subfolder other than `c/`) — the
app rotates/fills them the same way if no index is present.

Host tests: `python3 main/apps/pkcard/tests/test_pkcard.py`

Artwork is not shipped in git.
