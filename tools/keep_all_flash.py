#!/usr/bin/env python3
"""Keep-all flash one-shot: union open tips' registry/sources, print Mac flash help.

Never drops apps that appear in the base tree or any tip. Does **not** talk to
hardware unless you pass --do-flash (still refuses unless KEEP_ALL_ALLOW_FLASH=1).

Examples:

  # Plan: which apps each tip adds vs working tree
  python3 tools/keep_all_flash.py plan \\
      --base HEAD --tip cursor/social-battery-flash-21d2 --tip cursor/wear-mode-9936

  # Check working tree is a keep-all superset of tips (exit 1 if anything dropped)
  python3 tools/keep_all_flash.py check --tips-file tools/keep_all/tips.default.txt

  # Rewrite main/apps/registry.c + main/sources.cmake as the union
  python3 tools/keep_all_flash.py apply --tips-file tools/keep_all/tips.default.txt

  # Print Mac USB 230400 ESP32-C5 flash recipe (no serial I/O)
  python3 tools/keep_all_flash.py flash-help --port /dev/cu.usbserial-110
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))

from keep_all.flash_help import DEFAULT_BAUD, DEFAULT_PORT, mac_flash_recipe, short_flash_commands  # noqa: E402
from keep_all.union import (  # noqa: E402
    load_text_from_git,
    missing_apps,
    missing_sources,
    parse_cmake_list,
    parse_registry_apps,
    union_apps,
    union_registry_texts,
    union_sources,
    union_sources_texts,
)

REGISTRY = "main/apps/registry.c"
SOURCES = "main/sources.cmake"
DEFAULT_TIPS = Path(__file__).resolve().parent / "keep_all" / "tips.default.txt"


def _read_tips_file(path: Path) -> list[str]:
    tips = []
    for line in path.read_text().splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        tips.append(line)
    return tips


def _resolve_texts(repo: Path, base: str | None, tips: list[str], relpath: str) -> list[str]:
    texts: list[str] = []
    if base in (None, "", "WORKTREE", "worktree"):
        texts.append((repo / relpath).read_text())
    else:
        texts.append(load_text_from_git(repo, base, relpath))
    for tip in tips:
        if tip in ("WORKTREE", "worktree", "."):
            texts.append((repo / relpath).read_text())
        else:
            texts.append(load_text_from_git(repo, tip, relpath))
    return texts


def cmd_plan(args: argparse.Namespace) -> int:
    repo = Path(args.repo)
    tips = args.tip or _read_tips_file(Path(args.tips_file))
    base_reg = _resolve_texts(repo, args.base, [], REGISTRY)[0]
    base_apps = parse_registry_apps(base_reg)
    print(f"base ({args.base or 'WORKTREE'}): {len(base_apps)} apps")
    for a in base_apps:
        print(f"  {a}")
    have = set(base_apps)
    for tip in tips:
        tip_apps = parse_registry_apps(load_text_from_git(repo, tip, REGISTRY))
        added = [a for a in tip_apps if a not in have]
        print(f"\ntip {tip}: {len(tip_apps)} apps, +{len(added)} new vs running union")
        for a in added:
            print(f"  + {a}")
        have.update(tip_apps)
    unioned = union_apps(
        [base_apps]
        + [parse_registry_apps(load_text_from_git(repo, t, REGISTRY)) for t in tips]
    )
    print(f"\nunion: {len(unioned)} apps")
    for a in unioned:
        print(f"  {a}")
    return 0


def cmd_check(args: argparse.Namespace) -> int:
    repo = Path(args.repo)
    tips = args.tip or _read_tips_file(Path(args.tips_file))
    texts = _resolve_texts(repo, args.base, tips, REGISTRY)
    required = union_apps(parse_registry_apps(t) for t in texts)
    have = parse_registry_apps((repo / REGISTRY).read_text())
    miss = missing_apps(have, required)
    src_texts = _resolve_texts(repo, args.base, tips, SOURCES)
    req_src = union_sources(parse_cmake_list(t) for t in src_texts)
    have_src = parse_cmake_list((repo / SOURCES).read_text())
    miss_src = missing_sources(have_src, req_src)
    # Only require app sources that look like apps/<name>/...
    miss_src = [s for s in miss_src if s.startswith("apps/")]
    if miss or miss_src:
        if miss:
            print("registry missing apps:", ", ".join(miss), file=sys.stderr)
        if miss_src:
            print("sources.cmake missing:", ", ".join(miss_src), file=sys.stderr)
        return 1
    print(f"ok: worktree keeps all {len(required)} apps and app sources from tips")
    return 0


def cmd_apply(args: argparse.Namespace) -> int:
    repo = Path(args.repo)
    tips = args.tip or _read_tips_file(Path(args.tips_file))
    reg_texts = _resolve_texts(repo, args.base, tips, REGISTRY)
    apps, reg_out = union_registry_texts(reg_texts)
    src_texts = _resolve_texts(repo, args.base, tips, SOURCES)
    base_cmake = src_texts[0]
    toks, cmake_out = union_sources_texts(src_texts, base_cmake)
    if args.dry_run:
        print(reg_out)
        print("---")
        print(f"# SOLANA_OS_SRCS ({len(toks)} tokens)")
        for t in toks:
            print(t)
        return 0
    reg_path = repo / REGISTRY
    src_path = repo / SOURCES
    reg_path.write_text(reg_out)
    src_path.write_text(cmake_out)
    print(f"wrote {reg_path.relative_to(repo)} ({len(apps)} apps)")
    print(f"wrote {src_path.relative_to(repo)} ({len(toks)} SOLANA_OS_SRCS tokens)")
    return 0


def cmd_flash_help(args: argparse.Namespace) -> int:
    print(mac_flash_recipe(port=args.port, baud=args.baud, app_flash=not args.full_flash))
    print("# Short form:")
    print(short_flash_commands(port=args.port, baud=args.baud))
    return 0


def cmd_oneshot(args: argparse.Namespace) -> int:
    """Plan → apply (optional) → print flash-help. Never flashes by default."""
    rc = cmd_plan(args)
    if rc != 0:
        return rc
    if args.apply:
        rc = cmd_apply(args)
        if rc != 0:
            return rc
    print("\n# --- Mac USB flash recipe (not executed) ---\n")
    cmd_flash_help(args)
    if args.do_flash:
        if os.environ.get("KEEP_ALL_ALLOW_FLASH") != "1":
            print(
                "refusing --do-flash: set KEEP_ALL_ALLOW_FLASH=1 on the Mac host first",
                file=sys.stderr,
            )
            return 2
        port, baud = args.port, args.baud
        flash = "flash" if args.full_flash else "app-flash"
        cmd = ["idf.py", "-p", port, "-b", str(baud), flash]
        print("running:", " ".join(cmd), file=sys.stderr)
        return subprocess.call(cmd, cwd=str(Path(args.repo)))
    return 0


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Keep-all flash tooling: union tip registries so new apps never drop old ones."
    )
    p.add_argument("--repo", default=str(ROOT), help="solana-os repo root")
    sub = p.add_subparsers(dest="cmd", required=True)

    def add_tip_args(sp: argparse.ArgumentParser) -> None:
        sp.add_argument(
            "--base",
            default="WORKTREE",
            help="base ref for union (default: WORKTREE files)",
        )
        sp.add_argument(
            "--tip",
            action="append",
            default=[],
            help="tip git ref (repeatable). If omitted, uses --tips-file",
        )
        sp.add_argument(
            "--tips-file",
            default=str(DEFAULT_TIPS),
            help="file of tip refs (default: tools/keep_all/tips.default.txt)",
        )

    def add_flash_args(sp: argparse.ArgumentParser) -> None:
        sp.add_argument("--port", default=DEFAULT_PORT)
        sp.add_argument("--baud", type=int, default=DEFAULT_BAUD)
        sp.add_argument(
            "--full-flash",
            action="store_true",
            help="document/use full `idf.py flash` instead of app-flash",
        )

    sp = sub.add_parser("plan", help="show apps each tip adds vs base")
    add_tip_args(sp)
    sp.set_defaults(func=cmd_plan)

    sp = sub.add_parser("check", help="fail if worktree dropped any tip app/source")
    add_tip_args(sp)
    sp.set_defaults(func=cmd_check)

    sp = sub.add_parser("apply", help="rewrite registry.c + sources.cmake as the union")
    add_tip_args(sp)
    sp.add_argument("--dry-run", action="store_true", help="print union only")
    sp.set_defaults(func=cmd_apply)

    sp = sub.add_parser("flash-help", help="print Mac USB 230400 esp32c5 flash recipe")
    add_flash_args(sp)
    sp.set_defaults(func=cmd_flash_help)

    sp = sub.add_parser(
        "oneshot",
        help="plan (+ optional apply) then print flash-help; no hardware by default",
    )
    add_tip_args(sp)
    add_flash_args(sp)
    sp.add_argument("--apply", action="store_true", help="also rewrite registry/sources")
    sp.add_argument(
        "--do-flash",
        action="store_true",
        help="run idf.py flash (requires KEEP_ALL_ALLOW_FLASH=1)",
    )
    sp.set_defaults(func=cmd_oneshot)
    return p


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
