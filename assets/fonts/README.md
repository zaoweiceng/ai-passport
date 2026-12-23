<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# Fonts

This directory holds the source font used by the Passport Dashboard application and its license. The generated LVGL bitmap fonts are written to `main/fonts/`.

## Source

| File | Details |
| --- | --- |
| `src/NotoSansSC-Regular.otf` | Noto Sans SC Regular (Simplified Chinese), 8,331,336 bytes, SHA-256 `faa6c9df652116dde789d351359f3d7e5d2285a2b2a1f04a2d7244df706d5ea9` |
| `src/OFL.txt` | SIL Open Font License 1.1, copied from the LVGL bundled Noto Sans SC license file |

Noto Sans SC is distributed under the SIL Open Font License 1.1, which allows redistribution and embedding in firmware provided the license text is kept with the font. `src/OFL.txt` is the license for `src/NotoSansSC-Regular.otf`.

## Generated fonts

`python3 tools/gen_dash_fonts.py` reads `src/NotoSansSC-Regular.otf` and writes four LVGL 9 font sources into `main/fonts/`:

| File | Sizes | Character inventory |
| --- | --- | --- |
| `main/fonts/dash_font_12.c` | 12 px, 4 bpp, uncompressed | Printable ASCII + all GB2312 characters + every non-ASCII character found in `main/` sources and `host/config/*.json` |
| `main/fonts/dash_font_16.c` | 16 px, 4 bpp, uncompressed | Same inventory as 12 px |
| `main/fonts/dash_font_24.c` | 24 px, 4 bpp, uncompressed | Same inventory as 12 px (needed for large stat values and Chinese text) |
| `main/fonts/dash_font_40.c` | 40 px, 4 bpp, uncompressed | ASCII printable characters plus a few symbols |

Requirements: Node.js, `lv_font_conv@1.5.3` (the script looks for `lv_font_conv.js` at `DEFAULT_JS` or the path in the `LV_FONT_CONV_JS` environment variable, or next to the default location). The generated `.c` files are committed because the firmware build does not run Node.js.

- The 24 px font needs `CONFIG_LV_FONT_FMT_TXT_LARGE=y` because its glyph bitmap index exceeds 20 bits; the setting is already present in `sdkconfig.defaults`.
- The fonts are compiled into the firmware image; the default merged image is about 4.9 MB, leaving ample room in the 7 MiB factory partition.
- Regenerate the fonts whenever new Chinese display strings are added to `main/`; `python3 tools/check_glyphs.py` fails when a display string uses a character missing from the bundled fonts.
- Display strings in `main/dash_ui.c` pick fonts per widget: labels use 12 px, values use 12/16/24/40 depending on widget size and height, and the status bar uses 12 px.
