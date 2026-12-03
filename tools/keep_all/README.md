# Keep-all flash helpers

Union open tip `registry.c` / `sources.cmake` lists so a BP26 flash never drops
apps. Entry point: [`../keep_all_flash.py`](../keep_all_flash.py).

```bash
python3 tools/keep_all_flash.py plan --tips-file tools/keep_all/tips.default.txt
python3 tools/keep_all_flash.py check --tips-file tools/keep_all/tips.default.txt
python3 tools/keep_all_flash.py apply --dry-run --tips-file tools/keep_all/tips.default.txt
python3 tools/keep_all_flash.py flash-help --port /dev/cu.usbserial-110 --baud 230400
python3 tools/keep_all/tests/test_union.py
```

Full Mac USB / ESP32-C5 flow: project store `docs/keep-all-flash/README.md`.
Hardware flash is off by default (`KEEP_ALL_ALLOW_FLASH=1` required for `--do-flash`).
