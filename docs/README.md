<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# Passport Dashboard Documentation

<p align="center">
  <img src="/assets/images/logo-wordmark.png" alt="FoloToy wordmark" width="128">
</p>

Passport Dashboard turns a FoloToy AI Passport into a configurable secondary display for a computer or phone. The firmware renders pages of live metrics, text and sticker images from a declarative JSON configuration; the Go host collects metrics, connects over USB or Bluetooth and serves the browser configurator.

- **Application overview and quick start**: [root README](../README.md)
- **Features, configuration model, wire protocol, host architecture and HTTP API**: [dashboard.md](dashboard.md)
- **Font source, license and regeneration**: [assets/fonts/README.md](../assets/fonts/README.md)
- **Validation gate**: `./tools/validate.sh --static` and `./tools/validate.sh --firmware`

## Development

| Document | Content |
| --- | --- |
| [AI development guide](development/ai-guide.md) | Workflow, source-of-truth priority, BSP/application boundary, delivery format |
| [Engineering index](development/README.md) | Environment setup, build and test, firmware layout, coding conventions, CJK fonts |
| [Hardware development guide](hardware-design/AI_HARDWARE_DEVELOPMENT_GUIDE.md) | Board, pins, buses, display, battery and peripheral contract |
| [AI agent rules](../AGENTS.md) | Mandatory repository rules and task routing |
| [AI skills](../skills/README.md) | Development, setup, build, device-test and debug workflows |
| [Documentation conventions](contribution/doc-conventions.md) | Bilingual structure and link rules |
| [Commit and PR conventions](contribution/commit-and-pr.md) | Commit format and pull request rules |
| [Changelog](CHANGELOG.md) | Repository history |

Project-specific notes: `main/` holds the dashboard firmware (`dash_*.c`), `host/` holds the Go backend and embedded web configurator, and `components/bsp` holds the reusable board support package.
