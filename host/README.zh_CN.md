<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# passport-dash 主机后端

Passport Dashboard 的 Go 主机端：采集电脑指标、通过 USB 串口或 BLE 连接设备、提供内嵌网页配置器并推送实时数据。完整设计、协议与接口说明见 [docs/dashboard.zh_CN.md](../docs/dashboard.zh_CN.md)。

## 环境要求

- Go 1.26 或更新版本（模块依赖标准库以及 `gopsutil`、`go.bug.st/serial`、`tinygo.org/x/bluetooth`、`coder/websocket`、`golang.org/x/image`）。
- 不需要 Node.js 或前端构建步骤：`internal/web/static` 通过 `go:embed` 内嵌。
- 支持 Windows 与 macOS；Linux 未测试但应可构建，蓝牙依赖 BlueZ/D-Bus。

## 构建与运行

```bash
cd host
go build -o passport-dash ./cmd/passport-dash
./passport-dash                 # 浏览器打开 http://127.0.0.1:8765/
./passport-dash --lan           # 允许同一 Wi-Fi 下的手机打开配置器
```

| 参数 | 默认值 | 说明 |
| --- | --- | --- |
| `--port` | `8765` | HTTP 监听端口（未显式指定且被占用时自动尝试后续端口，并在启动日志打印实际地址） |
| `--lan` | 关闭 | 监听 `0.0.0.0` 而不是 `127.0.0.1`，并打印局域网地址 |
| `--serial` | 按设置（`auto`） | `auto` 自动发现 Espressif USB Serial/JTAG 端口，`off` 关闭 USB，也可直接指定端口名如 `COM5` |
| `--ble` | 按设置（`auto`） | `off` 关闭蓝牙扫描与连接 |
| `--data-hz` | 按设置（`1`，即 1 秒） | 指标推送频率（Hz）；网页端按「刷新间隔秒数」配置，0.1~5 秒（0.2~10 Hz） |
| `--dir` | 用户配置目录 + `passport-dash` | 状态与贴图目录 |
| `--once` | 关闭 | 以 JSON 打印版本、串口、设置和已存贴图后退出 |
| `--version` | 关闭 | 打印版本号后退出 |

## 数据目录

`state.json` 保存草稿与已应用配置、已应用 hash、场景规则、主机设置、最近设备记录和贴图元数据；上传贴图的 PNG 预览保存在 `assets/`。Windows 位于 `%AppData%\passport-dash`，macOS 位于 `~/Library/Application Support/passport-dash`。

## 网页配置器

打开程序打印的地址。标签页包括：设计（拖拽、缩放、旋转、图层、属性）、主题样式与 tokens 覆盖、页面与场景规则、贴图、设备与主机设置。预览按 240 × 320 渲染，使用与固件相同的 tokens。点「应用到副屏」下发草稿，点「从设备读取」把设备上的配置拉回。

## 测试

```bash
go test ./...
go vet ./...
```

测试覆盖帧解析、配置校验与 hash、设备数据消息构造、场景评估、图片转换、持久化和 HTTP 接口（设备未连接场景）。

## 平台说明

- **Windows**：USB Serial/JTAG 设备报告 VID `303A` / PID `1001`，可自动发现；存在 `nvidia-smi` 时用它采集 GPU 指标；前台应用通过 `user32` 获取。使用 `--lan` 时请在 Windows 防火墙中允许 `passport-dash`。
- **macOS**：串口为 `/dev/cu.usbmodem*`；蓝牙使用 CoreBluetooth，需要为终端应用授予蓝牙权限；蓝牙包需要 cgo，因此需在 macOS 本机构建。GPU 指标不采集，前台应用通过 `osascript` 获取。
- **手机**：页面为响应式并支持触控编辑；请让电脑与手机处于同一网络。
