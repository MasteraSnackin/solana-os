"""Print the Mac USB ESP32-C5 keep-all flash recipe (no hardware I/O)."""

from __future__ import annotations

from textwrap import dedent


DEFAULT_PORT = "/dev/cu.usbserial-110"
DEFAULT_BAUD = 230400
ALT_PORTS = ("/dev/cu.usbserial-10", "/dev/cu.usbserial-210")
BACKUP_ROOT = "$HOME/esp/badge-backup"


def mac_flash_recipe(
    port: str = DEFAULT_PORT,
    baud: int = DEFAULT_BAUD,
    app_flash: bool = True,
) -> str:
    flash_cmd = "app-flash" if app_flash else "flash"
    alts = " / ".join(ALT_PORTS)
    return dedent(
        f"""\
        # Keep-all flash — Mac USB / ESP32-C5 (BP26)
        # Host: macOS Terminal (not PowerShell). Baud {baud}. Port {port}.
        # Prefer app-flash so NVS / Wi-Fi creds survive. Full `flash` only if
        # the partition table changed.
        #
        # 1) IDF env (Homebrew Python 3.12 + unpinned tip is OK for local C5 builds)
        export IDF_TOOLS_PATH="$HOME/esp/.espressif"
        export SOLANA_OS_IDF_UNPINNED=1
        export PATH="/opt/homebrew/opt/python@3.12/libexec/bin:/opt/homebrew/bin:$PATH"
        . "$HOME/esp/esp-idf/export.sh"
        cd /path/to/solana-os
        idf.py set-target esp32c5

        # 2) Confirm the CH340 serial (also try {alts} if missing)
        ls {port} || ls /dev/cu.usbserial-*

        # 3) Chunked 16 MB backup BEFORE write (1 MB × 16) — flash backups often
        #    fail unless chunked at this baud.
        STAMP=$(date +%Y%m%d-%H%M%S)
        BDIR="{BACKUP_ROOT}/keep-all-$STAMP"
        mkdir -p "$BDIR"
        for i in $(seq 0 15); do
          OFF=$(printf "0x%x" $((i * 0x100000)))
          esptool --chip esp32c5 -p {port} -b {baud} read-flash $OFF 0x100000 \\
            "$BDIR/part-$(printf '%02d' $i).bin"
        done
        cat "$BDIR"/part-*.bin > "$BDIR/badge-backup.bin"
        cp "$BDIR/badge-backup.bin" "{BACKUP_ROOT}/badge-backup.bin"

        # 4) Build + flash (keep-all tip already unioned registry/sources)
        idf.py build
        idf.py -p {port} -b {baud} {flash_cmd}

        # 5) Hard reset, wait for console, dump apps (must be a SUPERSET of prior)
        #    python3 tools/badge.py --port {port} --reset "apps"

        # Restore only if boot fails:
        # esptool --chip esp32c5 -p {port} -b {baud} write-flash 0x0 \\
        #   {BACKUP_ROOT}/badge-backup.bin
        """
    )


def short_flash_commands(port: str = DEFAULT_PORT, baud: int = DEFAULT_BAUD) -> str:
    return dedent(
        f"""\
        idf.py set-target esp32c5
        idf.py build
        idf.py -p {port} -b {baud} app-flash
        """
    )
