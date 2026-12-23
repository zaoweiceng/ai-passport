<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# Passport Dashboard 副屏应用

本分支的应用是 Passport Dashboard：把 FoloToy AI Passport（ESP32-C3、8 MB Flash、240 × 320 屏幕、三枚按键）变成电脑或手机的可配置副屏。设备按页面渲染实时指标（CPU、GPU、内存、磁盘、网络、占用最高进程、前台应用、时间）、自由摆放的文字和贴图。主机端是一个小型 Go 程序，负责采集指标、通过 USB 或蓝牙连接设备，并提供带 240 × 320 高清预览的浏览器配置器；只有你确认后配置才会下发到设备。

<p align="center">
  <img src="assets/images/logo-wordmark.png" alt="FoloToy wordmark" width="128">
</p>

## 亮点

- **不是投屏**：屏幕显示的控件、布局、主题和数据绑定完全由你配置。
- **自由画布编辑**：在浏览器里对每个控件拖拽、缩放、旋转、调整图层、复制和删除；带吸附辅助线，顶部页面标签可新增/删除页面（最多 8 页，每页 16 个、总计 32 个组件），桌面与手机浏览器都可用。
- **主题与覆盖**：4 套内置主题、整份配置级 tokens 覆盖、调色板以及控件级样式变体。
- **贴图**：上传 PNG/JPEG/GIF，主机自动转换为设备格式，并在应用配置前自动补齐设备上缺失的贴图。
- **先预览再应用**：草稿单独保存；已应用配置用内容 hash 标识，设备接受配置后会回显该 hash。
- **USB 与蓝牙**：USB Serial/JTAG 与 BLE GATT 共用一套帧协议，主机优先 USB、其次蓝牙并自动重连。设备默认不广播，长按 UP 进入**设置 → 蓝牙配对**开启 2 分钟配对窗口；首次连接成功后配对信息保存在 NVS，之后自动广播重连。
- **手动与主机控制结合**：设备按键、主机切页指令、主机评估的场景规则、定时轮播，按此优先级生效。
- **刷新间隔可调**：主机按 0.1~5 秒（默认 1 秒）推送指标，可在网页端「设备与设置 → 主机设置」中调整。
- **省电**：无数据或按键 30 秒后降亮、60 秒后息屏（可配置 `dimSec`/`offSec`），新数据或任意按键唤醒；亮度、页码与配置保存在 NVS。

## 快速开始

固件（已激活 ESP-IDF 5.5.3，仓库根目录）：

```bash
idf.py build
idf.py merge-bin -o build/FoloToy-AI-Passport-full.bin
idf.py -p <端口> flash
```

主机（Go 1.26+）：

```bash
cd host
go build -o passport-dash ./cmd/passport-dash
./passport-dash              # 浏览器打开 http://127.0.0.1:8765/
./passport-dash --lan        # 同时供同一 Wi-Fi 下的手机访问
```

用支持数据传输的 USB 线连接 Passport（或使用蓝牙），打开网页，编辑布局后点击「应用到副屏」。

## 文档

| 文档 | 内容 |
| --- | --- |
| [docs/dashboard.zh_CN.md](docs/dashboard.zh_CN.md) | 应用功能、通信协议、配置模型、主机架构、HTTP API、构建与运行 |
| [assets/fonts/README.zh_CN.md](assets/fonts/README.zh_CN.md) | 字体来源、许可证、字符集与重新生成方法 |
| [AGENTS.zh_CN.md](AGENTS.zh_CN.md) | 仓库的 AI 开发规范 |
| [docs/development/engineering/environment-setup.zh_CN.md](docs/development/engineering/environment-setup.zh_CN.md) | 工具链准备 |
| [docs/development/engineering/build-and-test.zh_CN.md](docs/development/engineering/build-and-test.zh_CN.md) | 构建、烧录与校验命令 |
| [docs/development/engineering/firmware-layout.zh_CN.md](docs/development/engineering/firmware-layout.zh_CN.md) | 分区布局与烧录数据策略 |
| [docs/development/ai-guide.zh_CN.md](docs/development/ai-guide.zh_CN.md) | AI 开发流程与交付格式 |

## 验证

```bash
./tools/validate.sh --static     # 仓库检查 + 主机测试（C 与 Python）
cd host && go test ./...         # 主机后端单元测试
./tools/validate.sh --firmware   # 干净构建固件 + 合并镜像校验
```

构建结果、主机测试、设备端测试与未验证项需要分别报告；烧录前必须获得明确同意。

## 硬件基线

板级支持包位于 `components/bsp`（显示、LVGL 初始化、按键、电池、I2C）。本应用只初始化显示、按键与电池，不涉及 Wi-Fi、音频和麦克风。硬件细节以仓库的[硬件开发指南](docs/hardware-design/AI_HARDWARE_DEVELOPMENT_GUIDE.zh_CN.md)为准。
