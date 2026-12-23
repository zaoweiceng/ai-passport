<p align="right">
  <strong>简体中文</strong> · <a href="dashboard.md">English</a>
</p>

# Passport Dashboard 副屏应用

Passport Dashboard 把 FoloToy AI Passport（ESP32-C3、8 MB Flash、240 × 320 ST7789P3 屏幕、三枚 ADC 按键）变成电脑或手机的可配置副屏。设备按页面渲染实时指标、自由摆放的文字和贴图；主机端是一个内嵌网页配置器的 Go 单文件程序，同一套页面同时适配桌面浏览器和同一 Wi-Fi 下的手机。

设备不做投屏或桌面扩展：每个像素都来自一份声明式配置文档，以及主机推送的一小股指标数据流。

## 功能

- **自定义页面**：最多 8 页、每页 16 个控件、总计 32 个控件（配置 JSON 上限仍为 5 KB）；7 种控件：环形/半圆仪表盘（`ring` / `arc`）、进度条（`smooth` / `seg` / `solid`）、大号数值、文本（静态或绑定指标）、趋势图（最近 32 个采样点）、时钟、贴图。
- **自由画布**：在浏览器编辑器里，任何控件都可以拖拽移动、从四角手柄缩放、用顶部手柄旋转、调整图层顺序、用方向键微调、复制和删除；吸附辅助线让控件边缘与中心对齐，画布上方的页面标签可新增或删除页面（最多 8 页）。
- **样式与主题**：内置 4 套主题（`dark-glass` 深空玻璃、`light-minimal` 极简白、`neon` 霓虹赛博、`retro-lcd` 复古终端）；支持整份配置级 tokens 覆盖（背景、卡片、文字、次要色、强调色、圆角、边框、卡片透明度）、10 色调色板和控件级强调色/文字色/字号/变体/对齐/背景，以及按组件覆盖的背景不透明度（`style.bgAlpha`，0–100，缺省跟随主题 `cardAlpha`）。
- **先预览再应用**：浏览器用与固件一致的 tokens 和布局规则渲染 240 × 320 高清预览；草稿与已应用配置分开保存，并用 SHA-256 前缀标识当前设备上的配置。
- **四周 3px 安全边距**：真实屏幕贴边显示观感较差，因此组件被限制在距四边 3px 的区域内（编辑器的拖拽、缩放、属性输入、吸附均按此约束，主机端与固件解析时也会做同样的钳制，旧配置会自动收进安全区）；预览画布上的虚线框即安全区边界，顶栏与页码点不受影响。
- **双通道连接**：USB Serial/JTAG 与 BLE GATT 共用一套帧协议。主机优先尝试 USB，其次蓝牙并自动重连。设备端 BLE 默认不广播，长按上键进入「设置」→「蓝牙配对」后开启 2 分钟配对窗口，用主机端连接一次即记住并持久化，之后拔掉数据线即可通过蓝牙连接；再次长按上键可随时重新进入配对。
- **切页控制**：设备按键（UP/DOWN 翻页，OK 单击在 100/60/30 亮度间循环，OK 长按息屏/亮屏）、主机即时切页、主机评估的场景规则，以及固件内的定时轮播；优先级为 手动按键 > 主机指令 > 场景规则 > 定时轮播。
- **场景规则**：指标条件（`gt`、`gte`、`lt`、`lte`、`eq`、`ne`、`contains`，支持全部满足/任一满足）触发切页；新规则需连续稳定约 1.2 秒才切换，每条规则有保持时间。
- **贴图**：上传 PNG/JPEG/GIF，由主机转换为 RGB565 或 RGB565A8（最大 160 px、最大 65472 字节），存入 8 槽位、每槽 64 KiB 的 `assets` 分区；浏览器预览使用主机端保存的副本。
- **省电行为**：无数据或按键 30 秒后降亮、60 秒后息屏（可通过 `settings.dimSec` / `settings.offSec` 配置）但保持连接，新数据或任意按键唤醒；亮度、页码与配置保存在 NVS。

## 设备按键

| 操作 | 行为 |
| --- | --- |
| UP 长按 | 进入「设置」页（蓝牙配对 / 返回仪表盘）；设置页内长按上键退出，页面打开期间屏幕保持常亮 |
| UP / DOWN 单击 | 上一页 / 下一页（手动翻页后暂停定时轮播 `manualPauseSec` 秒）；设置页内为上下选择 |
| OK 单击 | 亮度 100 → 60 → 30 → 100 循环，显示 1.5 秒亮度浮层；息屏时先唤醒。设置页内为确认（开始配对 / 返回） |
| OK 长按 | 息屏 / 亮屏切换 |
| 任意键按下 | 唤醒屏幕并重置无操作计时（设置页内同样生效） |

## 仓库结构

| 路径 | 内容 |
| --- | --- |
| `main/dash_protocol.*` | 帧封装、CRC16/CRC32、流式解析器 |
| `main/dash_json.*` | 解析配置与数据消息用的轻量 JSON 读取器 |
| `main/dash_model.*` | 配置模型、校验、指标存储、数值格式化 |
| `main/dash_state.*` | 翻页轮播与电源/亮度状态机（纯 C，有主机测试） |
| `main/dash_store.*` | NVS 持久化（`dash` 命名空间：配置、hash、页码、亮度、贴图元数据） |
| `main/dash_assets.*` | `assets` 分区 mmap、槽位元数据、贴图 begin/data/end/abort/clear/list |
| `main/dash_usb.*`、`main/dash_ble.*` | USB Serial/JTAG 读写与 NimBLE GATT 服务端 |
| `main/dash_ui.*` | LVGL 9 渲染层：按页/配置重建界面、按 tick 更新数值、亮度浮层 |
| `main/dash_app.*` | 应用核心：协议任务、帧分发、按键处理、周期 tick |
| `main/dash_themes.*`、`main/dash_default_config.*` | 由 `host/config/themes.json` 与 `default_config.json` 生成 |
| `main/fonts/` | 生成的 `dash_font_12/16/24/40` LVGL 字体（Noto Sans SC，OFL 1.1） |
| `host/` | Go 主机后端与内嵌网页配置器 |
| `tests/test_dash_core.c` | 协议、JSON、配置模型与状态机的主机测试 |

## 通信协议

USB Serial/JTAG 与 BLE 使用同一种帧：

```text
AA 55 | ver(1)=1 | type(1) | seq(1) | len(u16 LE) | payload(len) | crc16(u16 LE)
```

- CRC16-CCITT（多项式 `0x1021`，初值 `0xFFFF`）覆盖 `ver` 到 `payload`。
- `type` 1 为 UTF-8 JSON，type 2 为贴图分片（`u32 offset 小端` + 字节数据）。
- 最大负载 6144 字节；解析器丢失同步后会在 `AA 55` 处重新同步。
- 设备应答把 `seq` 最高位置 1（`seq | 0x80`）；主机按 `t` 与请求名匹配应答。

JSON 消息的 `t` 字段：`hello`、`ping`/`pong`、`status`、`getstatus`、`getconfig`/`config.current`、`config`/`config.applied`、`page`/`ack`/`evt`、`data`、`getdata`、`asset.begin`、`asset.data`、`asset.end`、`asset.abort`、`asset.clear`、`asset.list`、`nack`。

- 主机下发 `{"t":"config","hash":"<16 位十六进制>","cfg":{...}}`；设备校验、保存后回显 `{"t":"config.applied","ok":true,"hash":"<相同>","page":n,"pages":m}`。hash 为主机规范化 JSON 的 SHA-256 前 8 字节。
- 主机按网页端设置的刷新间隔 0.1~5 秒（即 0.2~10 Hz，默认 1 秒）推送 `{"t":"data","ts":ms,"v":{...}}`；设备连接状态下超过 1 秒没收到数据会发送 `{"t":"getdata"}`。
- 设备事件形如 `{"t":"evt","k":"page","page":n,"src":"key|host|auto|config"}`、`{"t":"evt","k":"brightness","value":n}`、`{"t":"evt","k":"screen","on":true}`。
- 贴图：`asset.begin` 携带 `{id,w,h,fmt,size}`（fmt 0 为 RGB565，1 为 RGB565A8），`asset.data` 每次 4096 字节，`asset.end` 携带 `{id,crc}`（CRC32 十六进制），设备回显相同 CRC；整张位图不超过 65472 字节。

## 配置模型

一份配置是一个 JSON 文档（规范化后不超过 5120 字节），主机保存为草稿，设备把原始 JSON 存在 NVS：

- 顶层：`v`（1）、`name`、`theme`、可选的 `tokens` 覆盖、`settings`（`rotateSec` 0~600、`manualPauseSec` 0~600、`dimSec` 0~3600、`offSec` 0~3600、`wakeOnData`、`chrome`、`orient`）和 `pages`。
- 屏幕方向：`settings.orient` 取 `0`（竖屏 240×320，默认）、`90` / `270`（横屏 320×240）或 `180`（竖屏翻转）。设计页右上角的「方向」按钮每次顺时针旋转 90°：画布尺寸、预览顶栏、页码点与固件显示方向随之切换，组件本身保持正向与原尺寸不旋转（`rot` 只由用户在设计时设置），落出新画布 3px 安全区的组件会被自动收回画布内，供你按新方向重新摆放。固件通过 ST7789 的 MADCTL 硬件旋转切换，无需重新刷机。
- 页面：`id`（≤15 字符）、`title`（≤24 字节）、`widgets`。
- 控件：`id`、`type`、`x`（3~237，随宽度收紧）、`y`（3~317，随高度收紧）、`w`/`h`（8~234 / 8~314）、`rot`（-180~180）、`z`（-20~100）、`opacity`（0~100）、`metric`（≤23 字节）、`label`（≤24 字节）、`unit`（≤7 字节）、`min`/`max`、`text`（≤96 字节）、`asset`（≤11 字符）、`style`（`accent`、`color`、`size` sm/md/lg、`variant`、`align`、`bg` card/none、`bgAlpha` 0~100）。

`host/config/themes.json` 是主题 tokens 与调色板的唯一来源；`tools/gen_dash_assets.py` 会重新生成 `main/dash_themes.c/h` 与 `main/dash_default_config.c/h`，并校验默认配置的各项上限。

固件解析 tokens 时以所选主题为基底，再叠加配置中出现的 `tokens` 字段。

## 主机后端

`host/` 是 Go 模块（`passport-dash`），编译为内嵌网页资源的单个可执行文件。运行数据保存在用户数据目录（`state.json` 与 `assets/` 下的贴图预览）：Windows 为 `%AppData%\passport-dash`，macOS 为 `~/Library/Application Support/passport-dash`；可用 `--dir` 指定。

| 包 | 职责 |
| --- | --- |
| `cmd/passport-dash` | 命令行参数、HTTP 服务、优雅退出 |
| `internal/protocol` | 帧编解码与流式解析（与固件对应） |
| `internal/model` | 配置结构、规范化、校验、规范化 hash、主题 |
| `internal/device` | 链路管理、串口与 BLE 传输、请求/应答客户端、贴图上传 |
| `internal/metrics` | 指标目录与 1 Hz 采集（CPU、内存、磁盘、网络、GPU、占用最高进程、前台应用、时钟、主机） |
| `internal/scenes` | 场景规则校验与评估 |
| `internal/store` | 保存在用户配置目录 `passport-dash` 下的状态 JSON 与贴图目录 |
| `internal/imaging` | 图片解码、RGB565/RGB565A8 转换、PNG 预览生成 |
| `internal/web` | 内嵌的 `static/` 配置器 |
| `internal/server` | HTTP API、WebSocket 实时推送、后台循环（推数据、场景、状态、贴图） |

### HTTP API

| 方法与路径 | 用途 |
| --- | --- |
| `GET /api/state` | 启动数据：主题、调色板、指标目录、草稿与已应用元数据、设备状态、设置、场景、贴图、串口 |
| `GET/PUT /api/draft` | 读取或保存草稿（`{"config":{...}}` 或直接配置对象）；总是保存成功，校验错误放在 `meta.errors` |
| `POST /api/apply` | 校验配置、上传缺失贴图、下发配置、核对回显 hash 并记录为已应用 |
| `POST /api/read` | 读取设备上的配置，作为草稿和已应用配置 |
| `POST /api/page` | 请求设备切换到第 `n` 页 |
| `GET/PUT /api/scenes` | 读取或替换场景规则 |
| `GET/POST /api/assets` | 列出贴图或上传（`id`、base64 data URL 形式的 `data`、`maxDim`、`push`） |
| `GET/DELETE /api/assets/{id}` | 获取 PNG 预览或删除主机贴图；`POST /api/assets/{id}/push` 上传到设备 |
| `GET/PUT /api/settings` | 主机设置（`dataHz` 0.2~10、`serialPort` 为 `auto`/`off`/端口名、`ble`）；修改串口/蓝牙会触发重连 |
| `POST /api/ping` | 测量设备往返延迟 |
| `GET /api/ports` | 列出串口（自动标记 Espressif USB Serial/JTAG 设备） |
| `GET /api/ws` | WebSocket，每 250 ms 推送 `{"type":"live",...}` 快照（指标、设备状态、电量、忙碌标记、设备贴图、活跃规则、串口） |

### 指标采集

采集器每秒采样一次：CPU 占比、内存占比与已用 GiB、系统盘剩余 GiB 与占用率、网络上下行 KB/s、时钟时间与日期、主机名与用户名。Windows 下 GPU 利用率/显存/温度来自 `nvidia-smi`（可用时）；进程类指标（占用最高进程、前台应用）每隔一个 tick 采样。macOS 的 GPU 读取为占位实现，前台应用通过 `osascript` 获取。

## 构建与运行

固件（在已激活 ESP-IDF 5.5.3 的仓库根目录）：

```bash
idf.py build
idf.py merge-bin -o build/FoloToy-AI-Passport-full.bin
```

主机（Go 1.26 或更新）：

```bash
cd host
go build -o passport-dash ./cmd/passport-dash
./passport-dash                 # http://127.0.0.1:8765/
./passport-dash --lan           # 同时监听 0.0.0.0，供同一 Wi-Fi 下的手机访问
```

参数：`--port`（默认 8765，未显式指定且被占用时自动顺延）、`--lan`、`--serial auto|<端口>|off`、`--ble auto|off`、`--data-hz`、`--dir <数据目录>`、`--once`（打印状态与串口后退出）、`--version`。

- Windows：USB Serial/JTAG 会显示为 Espressif 端口（VID `303A`，PID `1001`），`auto` 模式会自动选中。首次使用 `--lan` 时 Windows 防火墙可能弹出授权框。若设备属性里勾选了"允许计算机关闭此设备以节约电源"导致空闲断连，建议取消勾选。打开 USB 串口时设备会复位一次，主机在约 2 秒内自动重试握手，属于正常现象。
- macOS：使用 `go build ./cmd/passport-dash` 构建；蓝牙通过 CoreBluetooth，需要给终端应用授予蓝牙权限；串口显示为 `/dev/cu.usbmodem*`。本次开发环境未编译或测试 macOS 构建。
- 手机：以 `--lan` 启动后，用手机浏览器打开 `http://<电脑局域网 IP>:8765/`；页面为响应式布局，画布编辑器支持触控。

## 验证

- `./tools/validate.sh --static`：仓库检查、字形覆盖、C 主机测试（`tests/test_dash_core.c` 及 BSP 测试）和 Python 工具测试。
- `cd host && go test ./...`：主机单元测试，覆盖协议帧、配置模型、设备消息构造、场景规则、图片转换、存储和 HTTP 接口。
- `./tools/validate.sh --firmware` 或 `./tools/validate.sh --all`：干净构建固件、合并镜像并校验分区布局。烧录需要明确确认，详见任务或合并请求中的交付说明。

## 已知限制

- BLE v1 使用开放式 GATT 服务，不加密；设备端以「设置 → 蓝牙配对」的 2 分钟广播窗口控制首次配对，连接成功后保存 `ble_pair` 并持续广播以便主机自动重连。需要额外安全性的场景请勿在公共环境开启配对。
- 设备设置页顶部与主机端设备页只显示电量百分比（`battery` 状态字段）；状态帧同时保留 `battMv` 原始电芯电压，仅供诊断，不在界面上展示。
- 设备没有触摸输入，所有布局编辑都在浏览器中完成。
- 配置更新为整份替换，没有局部补丁消息。
- 同一时间只保持一条主机链路：USB 与 BLE 都可用时优先 USB，未发现串口时使用 BLE。
- 本应用不初始化 Wi-Fi、音频与麦克风通路。
