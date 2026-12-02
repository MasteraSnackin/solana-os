#!/usr/bin/env python3
"""Host tests for keep-all registry / sources union."""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(HERE.parent))

from keep_all.union import (  # noqa: E402
    format_registry,
    missing_apps,
    parse_cmake_list,
    parse_registry_apps,
    rewrite_cmake_list,
    union_apps,
    union_sources,
)

BASE_REG = """
#include "core/os.h"
extern const os_app_t app_wifi, app_scanner, app_ledbadge, app_espnow, app_debug, app_settings, app_about;
const os_app_t *const os_apps[] = {
    &app_wifi,
    &app_scanner,
    &app_ledbadge,
    &app_espnow,
    &app_debug,
    &app_settings,
    &app_about,
};
const int os_app_count = sizeof(os_apps) / sizeof(os_apps[0]);
"""

TIP_SOCIAL = """
extern const os_app_t app_wifi, app_scanner, app_ledbadge, app_social_battery, app_espnow, app_about;
const os_app_t *const os_apps[] = {
    &app_wifi,
    &app_scanner,
    &app_ledbadge,
    &app_social_battery,
    &app_espnow,
    &app_about,
};
"""

TIP_WEAR = """
const os_app_t *const os_apps[] = {
    &app_wifi,
    &app_ledbadge,
    &app_social_battery,
    &app_wear_mode,
    &app_settings,
    &app_about,
};
"""

# Tip that would otherwise *drop* scanner if taken alone — union must keep it.
TIP_NAKED = """
const os_app_t *const os_apps[] = {
    &app_wifi,
    &app_social_battery,
    &app_about,
};
"""

BASE_CMAKE = """
set(SOLANA_OS_SRCS
    core/os.c
    apps/registry.c
    apps/wifi/wifi_app.c
    apps/scanner/scanner_app.c
    apps/ledbadge/ledbadge_app.c
    ${SOLANA_OS_LUA_VENDOR_SRCS}
)
set(SOLANA_OS_DEVICE_SRCS
    app_main.c
)
"""

TIP_CMAKE = """
set(SOLANA_OS_SRCS
    core/os.c
    apps/registry.c
    apps/wifi/wifi_app.c
    apps/ledbadge/ledbadge_app.c
    apps/social_battery/social_battery_app.c
    apps/wear_mode/wear_mode_app.c
)
"""


class UnionTests(unittest.TestCase):
    def test_parse_registry_order(self):
        apps = parse_registry_apps(BASE_REG)
        self.assertEqual(
            apps,
            [
                "app_wifi",
                "app_scanner",
                "app_ledbadge",
                "app_espnow",
                "app_debug",
                "app_settings",
                "app_about",
            ],
        )

    def test_union_inserts_after_predecessor(self):
        base = parse_registry_apps(BASE_REG)
        social = parse_registry_apps(TIP_SOCIAL)
        wear = parse_registry_apps(TIP_WEAR)
        out = union_apps([base, social, wear])
        self.assertIn("app_social_battery", out)
        self.assertIn("app_wear_mode", out)
        self.assertLess(out.index("app_ledbadge"), out.index("app_social_battery"))
        self.assertLess(out.index("app_social_battery"), out.index("app_wear_mode"))
        # Trailing system apps stay at the end region.
        self.assertLess(out.index("app_wear_mode"), out.index("app_espnow"))

    def test_union_never_drops_when_tip_omits(self):
        base = parse_registry_apps(BASE_REG)
        naked = parse_registry_apps(TIP_NAKED)
        out = union_apps([base, naked])
        self.assertEqual(missing_apps(out, base), [])
        self.assertIn("app_scanner", out)
        self.assertIn("app_social_battery", out)

    def test_format_roundtrip(self):
        apps = union_apps(
            [
                parse_registry_apps(BASE_REG),
                parse_registry_apps(TIP_SOCIAL),
                parse_registry_apps(TIP_WEAR),
            ]
        )
        text = format_registry(apps)
        self.assertEqual(parse_registry_apps(text), apps)

    def test_sources_union_keeps_base_and_adds_tip(self):
        base = parse_cmake_list(BASE_CMAKE)
        tip = parse_cmake_list(TIP_CMAKE)
        out = union_sources([base, tip])
        self.assertIn("apps/scanner/scanner_app.c", out)
        self.assertIn("apps/social_battery/social_battery_app.c", out)
        self.assertIn("apps/wear_mode/wear_mode_app.c", out)
        self.assertIn("${SOLANA_OS_LUA_VENDOR_SRCS}", out)
        rewritten = rewrite_cmake_list(BASE_CMAKE, out)
        self.assertEqual(parse_cmake_list(rewritten), out)


if __name__ == "__main__":
    raise SystemExit(unittest.main())
