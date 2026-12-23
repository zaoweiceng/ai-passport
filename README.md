<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# Passport Dashboard

Passport Dashboard is the application on this branch. It turns the FoloToy AI Passport (ESP32-C3, 8 MB Flash, 240 × 320 display, three buttons) into a configurable secondary display for a computer or phone. The device renders pages of live metrics (CPU, GPU, memory, disk, network, top process, foreground app, time), free-form text and sticker images. A small Go host collects the metrics, connects over USB or Bluetooth, and serves a browser configurator with a high-fidelity 240 × 320 preview; nothing is applied to the device until you confirm.

<p align="center">
  <img src="assets/images/logo-wordmark.png" alt="FoloToy wordmark" width="128">
</p>

## Highlights

- **No mirroring** — the screen shows exactly the widgets, layout, theme and data bindings you configure.
- **Free canvas editor** — drag, resize, rotate, layer, duplicate and delete every widget in the browser; works on desktop and phone browsers.
- **Themes and overrides** — four built-in themes, per-config token overrides, a palette, and per-widget style variants.
- **Stickers** — upload PNG/JPEG/GIF images; the host converts them for the device and pushes them automatically before applying a configuration.
- **Preview then apply** — the draft is saved separately; the applied configuration is identified by a content hash and the device echoes it after accepting the configuration.
- **USB and BLE** — open GATT service without pairing for the first version; the host prefers USB and reconnects automatically.
- **Manual and host control** — device keys, host page commands, host-evaluated scene rules and timed rotation, in that priority order.
- **Power aware** — dims and turns the panel off when no data arrives, wakes on new data or any key, and persists brightness/page/configuration in NVS.

## Quick start

Firmware (ESP-IDF 5.5.3 activated, repository root):

```bash
idf.py build
idf.py merge-bin -o build/FoloToy-AI-Passport-full.bin
idf.py -p <PORT> flash
```

Host (Go 1.26+):

```bash
cd host
go build -o passport-dash ./cmd/passport-dash
./passport-dash              # http://127.0.0.1:8765/
./passport-dash --lan        # also serve phones on the same Wi-Fi
```

Connect the Passport with a data-capable USB cable (or use Bluetooth), open the page, design the layout and click **Apply to device**.

## Documentation

| Document | Content |
| --- | --- |
| [docs/dashboard.md](docs/dashboard.md) | Application features, protocol, configuration model, host architecture, HTTP API, build and run |
| [host/README.md](host/README.md) | Host flags, data directory, web configurator, tests and platform notes |
| [assets/fonts/README.md](assets/fonts/README.md) | Font source, license, glyph inventory and regeneration |
| [AGENTS.md](AGENTS.md) | Repository development rules for AI agents |
| [docs/development/engineering/environment-setup.md](docs/development/engineering/environment-setup.md) | Toolchain setup |
| [docs/development/engineering/build-and-test.md](docs/development/engineering/build-and-test.md) | Build, flash and validation commands |
| [docs/development/engineering/firmware-layout.md](docs/development/engineering/firmware-layout.md) | Partition layout and flashing data policy |
| [docs/development/ai-guide.md](docs/development/ai-guide.md) | AI development workflow and delivery format |

## Validation

```bash
./tools/validate.sh --static     # repository checks + host tests (C and Go)
cd host && go test ./...         # host backend unit tests
./tools/validate.sh --firmware   # clean firmware build + merged image verification
```

Report build results, host tests, on-device tests and unverified items separately. Flashing requires explicit approval.

## Hardware baseline

The board provides the BSP under `components/bsp` (display, LVGL init, buttons, battery, I2C). This application initialises the display, buttons and battery only; Wi-Fi, audio and the microphone are left untouched. Hardware details follow the repository's [hardware development guide](docs/hardware-design/AI_HARDWARE_DEVELOPMENT_GUIDE.md).
