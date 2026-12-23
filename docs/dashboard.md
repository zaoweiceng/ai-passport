<p align="right">
  <a href="dashboard.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# Passport Dashboard

Passport Dashboard turns the FoloToy AI Passport (ESP32-C3, 8 MB Flash, 240 × 320 ST7789P3, three ADC buttons) into a configurable secondary display for a computer or phone. The device renders custom pages of live metrics, free-form text and sticker images. The host is a single Go binary with an embedded browser configurator, so the same page works on a desktop browser and on a phone connected to the same Wi-Fi network.

The device never mirrors a desktop. Every pixel comes from a declarative configuration document and a small stream of metric values pushed by the host.

## Features

- **Custom pages** — up to 8 pages, 16 widgets per page and 32 widgets in total (config JSON stays capped at 5 KB); 7 widget types: radial gauge (`ring` / `arc`), progress bar (`smooth` / `seg` / `solid`), large numeric stat, text (static or metric-bound), sparkline (last 32 samples), clock, and sticker image.
- **Free canvas** — every widget can be dragged, resized from its four corner handles, rotated with the top handle, reordered by layer, nudged with the keyboard, duplicated and deleted in the browser editor; snap guides align widget edges and centers with each other and with the 3 px safe area, and the page tabs above the canvas add or remove pages (up to 8).
- **Styles and themes** — 4 built-in themes (`dark-glass`, `light-minimal`, `neon`, `retro-lcd`), per-config token overrides (background, card, text, muted, accent, radius, border, card alpha), a 10-colour palette, and per-widget accent/colour/size/variant/alignment/background, and a per-widget background opacity override (`style.bgAlpha`, 0–100; omitted = inherit theme `cardAlpha`).
- **Preview before apply** — the browser renders a pixel-accurate 240 × 320 preview using the same tokens and layout rules as the firmware. The draft is saved separately from the applied configuration, and a SHA-256 prefix identifies what is currently on the device.
- **3 px safe margin** — content touching the real LCD edge looks rough, so every widget is kept inside a 3 px inset on all four sides. Dragging, resizing, property inputs and snapping all respect it, and the host and firmware clamp the same area when normalizing/parsing configs so older configs are pulled back in automatically. The dashed frame in the preview marks the safe area; the status bar and page dots are unaffected.
- **Two transports** — USB Serial/JTAG and BLE GATT share one frame protocol. The host tries USB first and falls back to BLE, reconnecting automatically. Device BLE is off by default: hold UP to open **Settings → Bluetooth pairing** for a 2-minute pairing window. After the host connects once, the pairing is remembered in NVS and the device keeps advertising so unplugging the USB cable switches to Bluetooth; hold UP again to re-open pairing at any time.
- **Page control** — device keys (UP/DOWN rotate pages, OK click cycles brightness 100/60/30, OK long press toggles the screen), host page commands, scene rules evaluated by the host, and timed rotation in the firmware. Priority: manual key > host command > scene rule > timed rotation.
- **Scene rules** — metric conditions (`gt`, `gte`, `lt`, `lte`, `eq`, `ne`, `contains`, all/any) switch to a page; a new rule must hold for about 1.2 s before it switches, and each rule has a hold time.
- **Stickers** — PNG/JPEG/GIF uploads are converted on the host to RGB565 or RGB565A8 (max 160 px, max 65472 bytes), stored in an 8-slot, 64 KiB-per-slot `assets` partition and previewed in the browser from the host copy.
- **Power behaviour** — the panel dims after 30 s and turns off after 60 s without data or key activity (configurable through `settings.dimSec` and `settings.offSec`) while the link stays alive; new data or any key wakes it. Brightness, page and configuration persist in NVS.

## Device controls

| Input | Action |
| --- | --- |
| UP long press | Open **Settings** (Bluetooth pairing / back to dashboard); long UP again leaves Settings. The screen stays on while Settings is open |
| UP / DOWN click | Previous / next page (pauses timed rotation for `manualPauseSec`); move the selection inside Settings |
| OK click | Cycle brightness 100 → 60 → 30 → 100; shows a 1.5 s overlay; wakes the screen if off. Inside Settings: confirm (start pairing / go back) |
| OK long press | Toggle panel on/off |
| Any key press | Wake the screen and reset the inactivity timer (also inside Settings) |

## Repository layout

| Path | Contents |
| --- | --- |
| `main/dash_protocol.*` | Framing, CRC16/CRC32, streaming parser |
| `main/dash_json.*` | Token-based JSON reader used for parsing configuration and data messages |
| `main/dash_model.*` | Configuration model, validation, metric store, numeric formatting |
| `main/dash_state.*` | Page rotation and power/brightness state machines (pure C, host-tested) |
| `main/dash_store.*` | NVS persistence (`dash` namespace: config, hash, page, brightness, assets metadata) |
| `main/dash_assets.*` | `assets` partition mmap, slot metadata, asset begin/write/end/abort/clear/list |
| `main/dash_usb.*`, `main/dash_ble.*` | USB Serial/JTAG reader/writer and NimBLE GATT server |
| `main/dash_ui.*` | LVGL 9 renderer: rebuild per page/config, value updates per tick, brightness overlay |
| `main/dash_app.*` | Application core: protocol task, frame dispatch, key handling, tick loop |
| `main/dash_themes.*`, `main/dash_default_config.*` | Generated from `host/config/themes.json` and `default_config.json` |
| `main/fonts/` | Generated `dash_font_12/16/24/40` LVGL fonts (Noto Sans SC, OFL 1.1) |
| `host/` | Go host backend and embedded web configurator |
| `tests/test_dash_core.c` | Host tests for protocol, JSON, model and state machines |

## Wire protocol

Both USB Serial/JTAG and BLE carry the same frames:

```text
AA 55 | ver(1)=1 | type(1) | seq(1) | len(u16 LE) | payload(len) | crc16(u16 LE)
```

- CRC16-CCITT (poly `0x1021`, init `0xFFFF`) covers `ver` through `payload`.
- `type` 1 = UTF-8 JSON, type 2 = sticker chunk (`u32 offset LE` + bytes).
- Maximum payload is 6144 bytes; the parser resynchronises on `AA 55` after corruption.
- Device replies set bit 7 of `seq` (`seq | 0x80`); hosts match replies by `t` and request name.

Messages (JSON `t` field): `hello`, `ping`/`pong`, `status`, `getstatus`, `getconfig`/`config.current`, `config`/`config.applied`, `page`/`ack`/`evt`, `data`, `getdata`, `asset.begin`, `asset.data`, `asset.end`, `asset.abort`, `asset.clear`, `asset.list`, `nack`.

- The host sends `{"t":"config","hash":"<16 hex>","cfg":{...}}`; the device validates, stores and echoes `{"t":"config.applied","ok":true,"hash":"<same>","page":n,"pages":m}`. The hash is the first 8 bytes of SHA-256 over the canonical JSON produced by the host.
- The host pushes `{"t":"data","ts":ms,"v":{...}}` at the configured refresh interval of 0.1–5 s, that is 0.2–10 Hz (default 1 s). If the device sees no data for more than one second while connected it sends `{"t":"getdata"}`.
- Device events look like `{"t":"evt","k":"page","page":n,"src":"key|host|auto|config"}`, `{"t":"evt","k":"brightness","value":n}` and `{"t":"evt","k":"screen","on":true}`.
- Stickers: `asset.begin` carries `{id,w,h,fmt,size}` (fmt 0 = RGB565, 1 = RGB565A8), `asset.data` carries 4096-byte chunks, `asset.end` carries `{id,crc}` as CRC32 hex; the device replies with the same CRC. The total bitmap must not exceed 65472 bytes.

## Configuration model

A configuration is one JSON document (normalised and limited to 5120 bytes) stored as the draft on the host and as raw JSON in NVS on the device:

- Top level: `v` (1), `name`, `theme`, optional `tokens` overrides, `settings` (`rotateSec` 0–600, `manualPauseSec` 0–600, `dimSec` 0–3600, `offSec` 0–3600, `wakeOnData`, `chrome`, `orient`), and `pages`.
- Screen orientation: `settings.orient` is `0` (portrait 240×320, default), `90` / `270` (landscape 320×240) or `180` (upside-down portrait). The **Orientation** button in the design toolbar rotates 90° clockwise each click: canvas size, preview chrome, page dots and the firmware display direction switch together, while widgets keep their own upright orientation and size (`rot` is set by the designer only) — widgets that fall outside the new 3 px safe area are pulled back inside so you can rearrange the page for the new shape. The firmware switches the ST7789 orientation in hardware through MADCTL, so no reflash is required.
- Page: `id` (≤15 chars), `title` (≤24 bytes), `widgets`.
- Widget: `id`, `type`, `x` (3–237 minus width), `y` (3–317 minus height), `w`/`h` (8–234 / 8–314), `rot` (-180–180), `z` (-20–100), `opacity` (0–100), `metric` (≤23 bytes), `label` (≤24 bytes), `unit` (≤7 bytes), `min`/`max`, `text` (≤96 bytes), `asset` (≤11 chars), `style` (`accent`, `color`, `size` sm/md/lg, `variant`, `align`, `bg` card/none, `bgAlpha` 0–100).

`host/config/themes.json` is the single source of truth for theme tokens and the palette; `tools/gen_dash_assets.py` regenerates `main/dash_themes.c/h` and `main/dash_default_config.c/h` and also validates the default configuration limits.

The device resolves tokens by starting from the selected theme and overlaying any `tokens` values present in the configuration.

## Host backend

`host/` is a Go module (`passport-dash`) that builds to a single executable with the web UI embedded. Runtime state lives in the per-user data directory (`state.json` plus sticker previews in `assets/`): `%AppData%\passport-dash` on Windows and `~/Library/Application Support/passport-dash` on macOS; `--dir` overrides it.

| Package | Responsibility |
| --- | --- |
| `cmd/passport-dash` | CLI flags, HTTP server, graceful shutdown |
| `internal/protocol` | Frame encode/decode and streaming parser (mirrors firmware) |
| `internal/model` | Configuration structs, normalisation, validation, canonical hash, themes |
| `internal/device` | Link manager, serial and BLE transports, request/response client, asset upload |
| `internal/metrics` | Metric catalog and 1 Hz collector (CPU, memory, disk, network, GPU, top process, foreground app, clock, host) |
| `internal/scenes` | Rule validation and evaluation |
| `internal/store` | JSON state file plus sticker directory in the per-user config directory (`passport-dash`) |
| `internal/imaging` | Image decode, RGB565/RGB565A8 conversion, PNG preview rendering |
| `internal/web` | Embedded `static/` configurator |
| `internal/server` | HTTP API, WebSocket live feed, background loops (push, scenes, status, assets) |

### HTTP API

| Method and path | Purpose |
| --- | --- |
| `GET /api/state` | Bootstrap payload: themes, palette, catalog, draft and applied metadata, device state, settings, scenes, assets, ports |
| `GET/PUT /api/draft` | Read or save the draft (`{"config":{...}}` or a bare config); always saves, validation errors are reported in `meta.errors` |
| `POST /api/apply` | Validate, upload missing stickers, push the configuration, verify the echoed hash and record it as applied |
| `POST /api/read` | Read the configuration stored on the device and make it the draft and applied configuration |
| `POST /api/page` | Ask the device to switch to page `n` |
| `GET/PUT /api/scenes` | Read or replace scene rules |
| `GET/POST /api/assets` | List stickers or upload one (`id`, `data` as a base64 data URL, `maxDim`, `push`) |
| `GET/DELETE /api/assets/{id}` | PNG preview or delete a host sticker; `POST /api/assets/{id}/push` uploads it to the device |
| `GET/PUT /api/settings` | Host settings (`dataHz` 0.2–10 Hz; UI exposes it as refresh interval 0.1–5 s, default 1 s; `serialPort` `auto`/`off`/port name, `ble`); serial/BLE changes trigger a reconnect |
| `POST /api/ping` | Measure device round-trip time |
| `GET /api/ports` | List serial ports (Espressif USB Serial/JTAG devices are flagged) |
| `GET /api/ws` | WebSocket pushing a `{"type":"live",...}` snapshot every 250 ms (metrics, device state, battery, busy flag, device assets, active rule, ports) |

### Metrics

Collector samples once per second: CPU percent, memory percent and used GiB, system disk free GiB and usage, network up/down KB/s, clock time and date, host name and user. GPU utilisation, memory and temperature come from `nvidia-smi` on Windows when available; process-based metrics (top process by CPU, foreground application) are sampled every other tick. On macOS the GPU reader is a stub and foreground app detection uses `osascript`.

## Build and run

Firmware (from the repository root, with ESP-IDF 5.5.3 activated):

```bash
idf.py build
idf.py merge-bin -o build/FoloToy-AI-Passport-full.bin
```

Host (Go 1.26 or newer):

```bash
cd host
go build -o passport-dash ./cmd/passport-dash
./passport-dash                 # http://127.0.0.1:8765/
./passport-dash --lan           # also listen on 0.0.0.0 for phones on the same Wi-Fi
```

Flags: `--port` (default 8765, automatically tries the next ports when not set explicitly and busy), `--lan`, `--serial auto|<port>|off`, `--ble auto|off`, `--data-hz`, `--dir <data dir>`, `--once` (print state and serial ports, then exit), `--version`.

- Windows: USB Serial/JTAG appears as an Espressif port (VID `303A`, PID `1001`) and is selected automatically in `auto` mode. Windows Firewall may ask permission the first time `--lan` is used. If "Allow the computer to turn off this device to save power" is enabled for the USB device, disable it if the link drops in idle. Opening the USB port resets the device once; the host retries the handshake for about 2 seconds, which is expected.
- macOS: build with `go build ./cmd/passport-dash`; the binary uses CoreBluetooth for BLE and needs Bluetooth permission for the terminal application. Serial ports appear as `/dev/cu.usbmodem*`. The macOS build has not been compiled or tested in this development environment.
- Phones: open `http://<computer LAN IP>:8765/` after starting with `--lan`; the page is responsive and the layout editor supports touch.

## Verification

- `./tools/validate.sh --static` runs repository checks, glyph coverage, C host tests (`tests/test_dash_core.c` and the BSP tests) and Python tool tests.
- `cd host && go test ./...` runs host unit tests: protocol framing, configuration model, device message building, scenes, imaging, store and HTTP API handlers.
- `./tools/validate.sh --firmware` or `./tools/validate.sh --all` builds the clean firmware, merges the image and verifies the layout. Flashing requires explicit approval; see the delivery notes in the task or pull request.

## Known limitations

- BLE v1 uses an open, unencrypted GATT service. Pairing is gated by the 2-minute pairing window on the device's Settings screen; after the first successful connection the device stores `ble_pair` in NVS and keeps advertising for automatic host reconnects. Do not open pairing in untrusted environments when confidentiality matters.
- The Settings screen and the host device tab show only the battery percentage (`battery` status field); the status frame also carries the raw cell voltage as `battMv` for diagnostics and it is not shown in the UI.
- The device has no touch input; all layout editing happens in the browser.
- Configuration updates replace the whole document; there is no partial patch message.
- Only one host link is kept at a time: USB is preferred when both USB and BLE are available, and BLE is used when no serial port is found.
- Wi-Fi, audio and microphone paths are not initialised by this application.
