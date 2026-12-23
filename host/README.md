<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# passport-dash host

Go host for Passport Dashboard: collects computer metrics, links to the device over USB serial or BLE, serves the embedded browser configurator and pushes live data. For the full design, protocol and API reference see [docs/dashboard.md](../docs/dashboard.md).

## Requirements

- Go 1.26 or newer (the module uses the standard library plus `gopsutil`, `go.bug.st/serial`, `tinygo.org/x/bluetooth`, `coder/websocket` and `golang.org/x/image`).
- No Node.js or web build step: `internal/web/static` is embedded with `go:embed`.
- Windows or macOS. Linux is untested but should build; BLE support depends on BlueZ/D-Bus.

## Build and run

```bash
cd host
go build -o passport-dash ./cmd/passport-dash
./passport-dash                 # open http://127.0.0.1:8765/
./passport-dash --lan           # allow phones on the same Wi-Fi to open the configurator
```

| Flag | Default | Meaning |
| --- | --- | --- |
| `--port` | `8765` | HTTP listen port (when not set explicitly and busy, the next ports are tried and the actual URL is printed) |
| `--lan` | off | Listen on `0.0.0.0` instead of `127.0.0.1`; prints LAN URLs |
| `--serial` | from settings (`auto`) | `auto` finds the Espressif USB Serial/JTAG port, `off` disables USB, or pass a port name such as `COM5` |
| `--ble` | from settings (`auto`) | `off` disables BLE scanning/connection |
| `--data-hz` | from settings (`2`) | Metric push rate, 0.2–10 Hz |
| `--dir` | user config dir + `passport-dash` | State and sticker directory |
| `--once` | off | Print version, serial ports, settings and stored assets as JSON, then exit |
| `--version` | off | Print the version and exit |

## Data directory

`state.json` stores the draft and applied configuration, applied hash, scene rules, host settings, known device record and sticker metadata. Uploaded sticker PNG previews live in `assets/`. On Windows this is `%AppData%\passport-dash`; on macOS `~/Library/Application Support/passport-dash`.

## Web configurator

Open the printed URL. Tabs: layout design (drag, resize, rotate, layers, properties), themes and token overrides, pages and scene rules, stickers, device and host settings. The preview renders at 240 × 320 with the same tokens the firmware uses. Use **Apply to device** to push the draft and **Read from device** to pull the configuration stored on the device.

## Tests

```bash
go test ./...
go vet ./...
```

The tests cover frame parsing, configuration validation and hashing, device data message building, scene evaluation, image conversion, persistence and the HTTP handlers (with a disconnected device).

## Platform notes

- **Windows**: USB Serial/JTAG devices report VID `303A` / PID `1001` and are detected automatically. `nvidia-smi` is used for GPU metrics when present; foreground app detection uses `user32`. Allow `passport-dash` through Windows Firewall when using `--lan`.
- **macOS**: serial ports are `/dev/cu.usbmodem*`; BLE uses CoreBluetooth and requires Bluetooth permission for the terminal app. Builds on macOS need cgo for the BLE package. GPU metrics are not collected and foreground apps are read with `osascript`.
- **Phones**: the page is responsive and supports touch editing; keep the computer and phone on the same network.
