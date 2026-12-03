# Arcade ROM packs (Galaga / Pac-Man / Donkey Kong)

The **Arcade** app on Solana OS (BP26) ships **native recreations** of the
three classic galagino titles so keep-all OTA stays under the 4 MB slot.
Optional user-supplied MAME ROM sets may be placed on the microSD card for
inventory / future authentic packs — **never commit ROM dumps to git**.

## Legal

Arcade ROM images (Namco Galaga Rev. B, Midway Pac-Man, Nintendo Donkey Kong
US set 1, etc.) are copyrighted. You must own a lawful copy (or use only
files you are otherwise licensed to use). This repository and the firmware
image do **not** include ROM dumps, converted tilemaps derived from them, or
Marat Fayzullin’s proprietary Z80 sources.

Do not upload commercial ROM zips to the Solana OS repo, PRs, or CI artifacts.

## SD layout

```
/sdcard/arcade/README.txt          (optional copy of this note)
/sdcard/arcade/galaga.pak          (optional pack — see arcade_pack.py)
/sdcard/arcade/pacman.pak
/sdcard/arcade/dkong.pak
/sdcard/arcade/galaga/             (optional raw MAME folder)
/sdcard/arcade/pacman/
/sdcard/arcade/dkong/
```

The badge picker shows `ROM pack on SD` when a `.pak` or folder is present.
Native cores always run; packs are detected for status and tooling.

## Building a `.pak` (host)

Place a complete MAME romset in a working directory, then:

```bash
python3 tools/arcade/arcade_pack.py pacman /path/to/pacman-roms -o pacman.pak
python3 tools/arcade/arcade_pack.py galaga /path/to/galaga-roms -o galaga.pak
python3 tools/arcade/arcade_pack.py dkong  /path/to/dkong-roms  -o dkong.pak
```

Copy the `.pak` files onto the card (for example with `tools/sd_put.py`):

```bash
python3 tools/sd_put.py pacman.pak /arcade/pacman.pak
```

Expected raw filenames match [harbaum/galagino roms/README](https://github.com/harbaum/galagino/blob/main/roms/README.md).

## Reference

- [harbaum/galagino](https://github.com/harbaum/galagino) — ESP32 arcade emulator
  that inspired this trio launcher.
