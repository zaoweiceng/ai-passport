<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# Passport Dashboard 文档

<p align="center">
  <img src="/assets/images/logo-wordmark.png" alt="FoloToy wordmark" width="128">
</p>

Passport Dashboard 把 FoloToy AI Passport 变成电脑或手机的可配置副屏。固件根据声明式 JSON 配置渲染页面上的实时指标、文字与贴图；Go 主机端负责采集指标、通过 USB 或蓝牙连接设备，并提供浏览器配置器。

- **应用概览与快速开始**：[根目录 README](../README.zh_CN.md)
- **功能、配置模型、通信协议、主机架构与 HTTP API**：[dashboard.zh_CN.md](dashboard.zh_CN.md)
- **字体来源、许可证与重新生成**：[assets/fonts/README.zh_CN.md](../assets/fonts/README.zh_CN.md)
- **校验入口**：`./tools/validate.sh --static` 与 `./tools/validate.sh --firmware`

## 开发文档

| 文档 | 内容 |
| --- | --- |
| [AI 开发指南](development/ai-guide.zh_CN.md) | 工作流、事实来源优先级、BSP/应用边界、交付格式 |
| [工程文档索引](development/README.zh_CN.md) | 环境准备、构建与测试、分区布局、编码规范、中文字体 |
| [硬件开发指南](hardware-design/AI_HARDWARE_DEVELOPMENT_GUIDE.zh_CN.md) | 开发板、引脚、总线、显示、电池与外设约定 |
| [AI 代理规范](../AGENTS.zh_CN.md) | 强制仓库规则与任务路由 |
| [AI 技能](../skills/README.zh_CN.md) | 开发、环境、构建、真机测试与调试工作流 |
| [文档规范](contribution/doc-conventions.zh_CN.md) | 双语结构与链接规则 |
| [提交与 PR 规范](contribution/commit-and-pr.zh_CN.md) | 提交格式与 PR 规则 |
| [更新日志](CHANGELOG.zh_CN.md) | 仓库变更记录 |

仓库结构提示：`main/` 为仪表盘固件（`dash_*.c`），`host/` 为 Go 主机端与内嵌网页配置器，`components/bsp` 为可复用的板级支持包。
