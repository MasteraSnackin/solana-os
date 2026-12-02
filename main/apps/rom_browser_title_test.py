#!/usr/bin/env python3
"""Host check for rom_browser_title() rules (mirrors main/apps/rom_browser.c)."""

from __future__ import annotations

import re
import sys

TAGS = {
    "USA",
    "Japan",
    "Europe",
    "World",
    "Unl",
    "Unlicensed",
    "SGB",
    "Enhanced",
    "Rev",
    "RevA",
    "RevB",
    "Rev1",
    "Rev2",
    "Proto",
    "Beta",
    "Sample",
    "Demo",
    "Hack",
    "En",
    "Fr",
    "De",
    "Es",
    "It",
    "Pt",
    "Nl",
    "Sv",
    "No",
    "Da",
    "Fi",
    "Zh",
    "Ko",
    "Ru",
    "Ja",
    "EnFr",
    "EnEs",
}

CASES = [
    ("Dig_Dug_Japan.nes", "Dig Dug"),
    ("Bomberman_USA.nes", "Bomberman"),
    ("Super_Mario_Bros._World.nes", "Super Mario Bros."),
    ("Contra_1993_Unl.nes", "Contra 1993"),
    ("Double_Dragon_II_-_The_Revenge_Europe.nes", "Double Dragon II - The Revenge"),
    ("Bomberman_Quest_USA_SGB_Enhanced.gbc", "Bomberman Quest"),
    ("Metal_Gear_Solid_Europe_En_Fr_De_Es_It.gbc", "Metal Gear Solid"),
    ("Dance_Dance_Revolution_GB2_Japan.gbc", "Dance Dance Revolution GB2"),
    ("1942.nes", "1942"),
    ("roms/nested/Foo_Bar_USA.gba", "Foo Bar"),
]


def title(name: str) -> str:
    base = name.rsplit("/", 1)[-1]
    if "." in base:
        base = base.rsplit(".", 1)[0]
    base = base.replace("_-_", " - ").replace("_", " ")
    base = re.sub(r"\s+", " ", base).strip()
    parts = base.split(" ")
    while parts and parts[-1] in TAGS:
        parts.pop()
    return " ".join(parts) or name


def main() -> int:
    failed = 0
    for src, exp in CASES:
        got = title(src)
        if got != exp:
            print(f"FAIL {src!r}: got {got!r}, want {exp!r}")
            failed += 1
        else:
            print(f"ok   {src!r} -> {got!r}")
    if failed:
        print(f"{failed} failed")
        return 1
    print("all ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
