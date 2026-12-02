"""Union `registry.c` and `sources.cmake` across tip trees.

Keep-all rule: never drop an app that already appears in the base or any tip.
New apps are inserted after their tip-local predecessor when that predecessor
already exists in the union; otherwise they append before the trailing system
apps (espnow / debug / settings / about).
"""

from __future__ import annotations

import re
from pathlib import Path
from typing import Iterable, List, Sequence, Tuple

TRAILING_APPS = ("app_espnow", "app_debug", "app_settings", "app_about")

EXTERN_RE = re.compile(
    r"extern\s+const\s+os_app_t\s+([^;]+);",
    re.MULTILINE,
)
APP_REF_RE = re.compile(r"&?(app_[A-Za-z0-9_]+)")
ARRAY_RE = re.compile(
    r"const\s+os_app_t\s*\*\s*const\s+os_apps\s*\[\s*\]\s*=\s*\{(.*?)\};",
    re.DOTALL,
)
SRCS_BLOCK_RE = re.compile(
    r"(set\(\s*SOLANA_OS_SRCS\s*)(.*?)(\n\))",
    re.DOTALL,
)
DEVICE_BLOCK_RE = re.compile(
    r"(set\(\s*SOLANA_OS_DEVICE_SRCS\s*)(.*?)(\n\))",
    re.DOTALL,
)
SRC_TOKEN_RE = re.compile(r"\$\{[^}]+\}|[A-Za-z0-9_./${}-]+\.[A-Za-z0-9]+")


def parse_registry_apps(text: str) -> List[str]:
    """Return launcher order of `app_*` symbols from `os_apps[]` (preferred)
    or from `extern` lines if the array is missing."""
    m = ARRAY_RE.search(text)
    if m:
        apps = APP_REF_RE.findall(m.group(1))
        # Keep first occurrence only (defensive).
        out: List[str] = []
        seen = set()
        for a in apps:
            if a not in seen:
                seen.add(a)
                out.append(a)
        return out

    apps = []
    seen = set()
    for block in EXTERN_RE.findall(text):
        for a in APP_REF_RE.findall(block):
            if a not in seen:
                seen.add(a)
                apps.append(a)
    return apps


def parse_cmake_list(text: str, which: str = "SOLANA_OS_SRCS") -> List[str]:
    """Parse tokens inside `set(SOLANA_OS_SRCS ...)` or DEVICE list."""
    pat = SRCS_BLOCK_RE if which == "SOLANA_OS_SRCS" else DEVICE_BLOCK_RE
    m = pat.search(text)
    if not m:
        return []
    body = m.group(2)
    # Drop line comments.
    cleaned = []
    for line in body.splitlines():
        if "#" in line:
            line = line.split("#", 1)[0]
        cleaned.append(line)
    return SRC_TOKEN_RE.findall("\n".join(cleaned))


def _insert_keep_all(base: Sequence[str], tip: Sequence[str],
                     trailing: Sequence[str] = TRAILING_APPS) -> List[str]:
    """Union `tip` into `base` without dropping anything."""
    out = list(base)
    present = set(out)
    trailing_set = set(trailing)

    def append_before_trailing(name: str) -> None:
        # Prefer inserting before the first trailing app that already exists.
        for t in trailing:
            if t in present:
                out.insert(out.index(t), name)
                present.add(name)
                return
        out.append(name)
        present.add(name)

    for i, name in enumerate(tip):
        if name in present:
            continue
        # Walk tip predecessors for an anchor that already exists.
        placed = False
        for j in range(i - 1, -1, -1):
            pred = tip[j]
            if pred in present and pred not in trailing_set:
                out.insert(out.index(pred) + 1, name)
                present.add(name)
                placed = True
                break
        if not placed:
            append_before_trailing(name)
    return out


def union_apps(sequences: Iterable[Sequence[str]]) -> List[str]:
    seqs = list(sequences)
    if not seqs:
        return []
    out = list(seqs[0])
    for tip in seqs[1:]:
        out = _insert_keep_all(out, tip)
    return out


def union_sources(sequences: Iterable[Sequence[str]]) -> List[str]:
    """Order-preserving union of cmake source tokens."""
    out: List[str] = []
    seen = set()
    for seq in sequences:
        for tok in seq:
            if tok not in seen:
                seen.add(tok)
                out.append(tok)
    return out


def format_registry(apps: Sequence[str], header_comment: str | None = None) -> str:
    comment = header_comment or (
        "// Every installed app, in launcher order. To add an app: create\n"
        "// apps/<name>/<name>_app.c exporting an os_app_t, add it to SOLANA_OS_SRCS in\n"
        "// main/sources.cmake (the badge and the emulator both build from it) and list\n"
        "// it here.\n"
    )
    # Pack externs ~8 per line.
    lines = [comment.rstrip(), "", '#include "core/os.h"', ""]
    chunk: List[str] = []
    for a in apps:
        chunk.append(a)
        if len(chunk) >= 8:
            lines.append("extern const os_app_t " + ", ".join(chunk) + ";")
            chunk = []
    if chunk:
        lines.append("extern const os_app_t " + ", ".join(chunk) + ";")
    lines.append("")
    lines.append("const os_app_t *const os_apps[] = {")
    for a in apps:
        if a == "app_beacon":
            lines.append(f"    &{a},            // only on badges paired as a quest beacon (visible())")
        else:
            lines.append(f"    &{a},")
    lines.append("};")
    lines.append("")
    lines.append("const int os_app_count = sizeof(os_apps) / sizeof(os_apps[0]);")
    lines.append("")
    return "\n".join(lines)


def rewrite_cmake_list(text: str, tokens: Sequence[str], which: str = "SOLANA_OS_SRCS") -> str:
    """Replace the body of set(SOLANA_OS_SRCS ...) preserving surrounding file text."""
    pat = SRCS_BLOCK_RE if which == "SOLANA_OS_SRCS" else DEVICE_BLOCK_RE
    m = pat.search(text)
    if not m:
        raise ValueError(f"could not find set({which} ...) in cmake text")
    body_lines = ["\n"]
    for tok in tokens:
        body_lines.append(f"    {tok}\n")
    return text[: m.start(2)] + "".join(body_lines) + text[m.start(3) :]


def load_text_from_git(repo: Path, ref: str, relpath: str) -> str:
    import subprocess

    r = subprocess.run(
        ["git", "-C", str(repo), "show", f"{ref}:{relpath}"],
        check=True,
        capture_output=True,
        text=True,
    )
    return r.stdout


def union_registry_texts(texts: Sequence[str]) -> Tuple[List[str], str]:
    apps = union_apps(parse_registry_apps(t) for t in texts)
    return apps, format_registry(apps)


def union_sources_texts(texts: Sequence[str], base_cmake: str) -> Tuple[List[str], str]:
    toks = union_sources(parse_cmake_list(t, "SOLANA_OS_SRCS") for t in texts)
    return toks, rewrite_cmake_list(base_cmake, toks, "SOLANA_OS_SRCS")


def missing_apps(have: Sequence[str], required: Sequence[str]) -> List[str]:
    have_set = set(have)
    return [a for a in required if a not in have_set]


def missing_sources(have: Sequence[str], required: Sequence[str]) -> List[str]:
    have_set = set(have)
    return [s for s in required if s not in have_set]
