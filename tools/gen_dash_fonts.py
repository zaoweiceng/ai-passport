#!/usr/bin/env python3
"""Generate the LVGL Chinese/Latin subset fonts for the dashboard application.

Outputs main/fonts/dash_font_<size>.c. The character inventory is the union of:
  * printable ASCII (U+0020..U+007E)
  * all GB2312 characters (6763 hanzi + punctuation/symbols)
  * every non-ASCII character that appears in main/ sources or the default config
    (so newly added static UI strings are always covered)

Font sizes 12 and 16 carry the full inventory; 24 and 40 are numeric/Latin display
fonts (ASCII plus a few unit symbols).

Requires: node and lv_font_conv (npm install lv_font_conv@1.5.3). Point
LV_FONT_CONV_JS at .../lv_font_conv/lv_font_conv.js if it is not next to the
default location.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FONT_SRC = ROOT / "assets" / "fonts" / "src" / "NotoSansSC-Regular.otf"
OUT_DIR = ROOT / "main" / "fonts"
DEFAULT_JS = Path("D:/tools/fonttools/node_modules/lv_font_conv/lv_font_conv.js")

EXTRA_SYMBOLS = "\u00b0\u00b7\u00d7\u2014\u2026\u2191\u2193\u00b1"


def gb2312_chars() -> set[str]:
    chars: set[str] = set()
    for hi in range(0xA1, 0xF8):
        for lo in range(0xA1, 0xFF):
            try:
                chars.add(bytes([hi, lo]).decode("gb2312"))
            except UnicodeDecodeError:
                continue
    return chars


def source_chars() -> set[str]:
    chars: set[str] = set()
    roots = [ROOT / "main", ROOT / "host" / "config"]
    for base in roots:
        for path in base.rglob("*"):
            if not path.is_file():
                continue
            if path.parts[-2:] == ("main", "fonts"):
                continue
            if path.suffix not in {".c", ".h", ".json"}:
                continue
            for ch in path.read_text(encoding="utf-8", errors="ignore"):
                if ord(ch) >= 0x80:
                    chars.add(ch)
    return chars


def build_inventory(kind: str) -> str:
    ascii_chars = {chr(c) for c in range(0x20, 0x7F)}
    if kind == "cjk":
        chars = ascii_chars | gb2312_chars() | source_chars() | set(EXTRA_SYMBOLS)
    else:
        chars = ascii_chars | set(EXTRA_SYMBOLS)
    # Control characters never belong in a font.
    return "".join(sorted(ch for ch in chars if ord(ch) >= 0x20))


def generate(size: int, kind: str, js_path: Path, out_name: str) -> Path:
    symbols = build_inventory(kind)
    out_path = OUT_DIR / out_name
    cmd = [
        "node",
        str(js_path),
        "--font", str(FONT_SRC),
        "--symbols", symbols,
        "--size", str(size),
        "--bpp", "4",
        "--format", "lvgl",
        "--no-compress",
        "--no-kerning",
        "--lv-font-name", out_name[:-2],
        "--lv-include", "lvgl.h",
        "--output", out_path.relative_to(ROOT).as_posix(),
    ]
    print(f"generating {out_name}: size={size} glyphs={len(symbols)}", flush=True)
    result = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode != 0:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(f"lv_font_conv failed for {out_name}")
    warnings = [line for line in (result.stdout + result.stderr).splitlines() if "WARN" in line]
    for line in warnings[:10]:
        print("  " + line)
    print(f"  wrote {out_path.relative_to(ROOT).as_posix()} ({out_path.stat().st_size} bytes)")
    return out_path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--js", default=os.environ.get("LV_FONT_CONV_JS", str(DEFAULT_JS)))
    parser.add_argument("--only", default="", help="comma separated sizes, e.g. 12,16")
    args = parser.parse_args()
    js_path = Path(args.js)
    if not js_path.exists():
        raise SystemExit(
            f"lv_font_conv not found at {js_path}. Install it with: npm install lv_font_conv@1.5.3"
        )
    if not FONT_SRC.exists():
        raise SystemExit(f"font source missing: {FONT_SRC}")
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    jobs = [(12, "cjk"), (16, "cjk"), (24, "cjk"), (40, "latin")]
    only = {int(x) for x in args.only.split(",") if x.strip()} if args.only else None
    for size, kind in jobs:
        if only is not None and size not in only:
            continue
        generate(size, kind, js_path, f"dash_font_{size}.c")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
