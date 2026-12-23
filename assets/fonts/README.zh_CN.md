<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# 字体

本目录保存 Passport Dashboard 应用使用的源字体及其许可证；生成的 LVGL 位图字体输出到 `main/fonts/`。

## 源文件

| 文件 | 说明 |
| --- | --- |
| `src/NotoSansSC-Regular.otf` | Noto Sans SC Regular（简体中文），8,331,336 字节，SHA-256 `faa6c9df652116dde789d351359f3d7e5d2285a2b2a1f04a2d7244df706d5ea9` |
| `src/OFL.txt` | SIL Open Font License 1.1，取自 LVGL 自带的 Noto Sans SC 许可证文件 |

Noto Sans SC 采用 SIL Open Font License 1.1 授权，允许再分发并嵌入固件，前提是随字体保留许可证文本。`src/OFL.txt` 即 `src/NotoSansSC-Regular.otf` 对应的许可证。

## 生成的字体

`python3 tools/gen_dash_fonts.py` 读取 `src/NotoSansSC-Regular.otf`，在 `main/fonts/` 下生成四个 LVGL 9 字体源文件：

| 文件 | 字号 | 字符集 |
| --- | --- | --- |
| `main/fonts/dash_font_12.c` | 12 px，4 bpp，不压缩 | 可打印 ASCII + 全部 GB2312 字符 + `main/` 源码与 `host/config/*.json` 中出现的所有非 ASCII 字符 |
| `main/fonts/dash_font_16.c` | 16 px，4 bpp，不压缩 | 与 12 px 相同 |
| `main/fonts/dash_font_24.c` | 24 px，4 bpp，不压缩 | 与 12 px 相同（用于大号数值与中文文本） |
| `main/fonts/dash_font_40.c` | 40 px，4 bpp，不压缩 | 可打印 ASCII 加少量符号 |

依赖：Node.js 与 `lv_font_conv@1.5.3`（脚本会在 `DEFAULT_JS` 指向的位置、环境变量 `LV_FONT_CONV_JS` 指定的路径或默认位置附近查找 `lv_font_conv.js`）。生成的 `.c` 文件需要提交，因为固件构建过程不运行 Node.js。

- 24 px 字体需要 `CONFIG_LV_FONT_FMT_TXT_LARGE=y`（其位图索引超过 20 位），该配置已写入 `sdkconfig.defaults`。
- 字体编译进固件镜像：当前构建约 4.5 MiB，7 MiB 的 factory 分区还剩 36% 空间。
- 在 `main/` 中新增中文显示文案后需要重新生成字体；`python3 tools/check_glyphs.py` 会在显示文案用到内置字体缺失的字符时报错。
- `main/dash_ui.c` 按控件选择字体：标签用 12 px，数值按控件尺寸与高度选用 12/16/24/40 px，状态栏用 12 px。
