# MicroPot-C5

[![CI](https://github.com/SmallStackApple/micropot-c5/actions/workflows/ci.yml/badge.svg)](https://github.com/SmallStackApple/micropot-c5/actions/workflows/ci.yml)

MicroPot-C5 是一个面向资源受限 ESP32-C5 的多虚拟设备蜜罐项目。它在一块 N16R8 模组（16 MB flash、8 MB PSRAM）上组合品牌应用行为、协议实现和 L3/L4 线行为，把多个 IPv4 身份映射到同一物理接口，并通过认证管理流把 JSONL 事件发送到 PC 管理端。

项目可用于实验网络、内部欺骗网络以及**经过授权**的其他部署环境。隔离网络是一种常见选择，不是蜜罐运行的硬性前提。它模拟设备身份、提供伪登录页面并记录凭据，部署前应阅读 [`SECURITY.md`](SECURITY.md) 和 [`docs/OPERATIONS.md`](docs/OPERATIONS.md#部署边界与非隔离网络)。

> **用途边界：** 只在你拥有或获得明确授权的网络与主机上部署蜜罐和主动测试。模拟凭据与收集到的凭据应按敏感日志处理。

## 当前支持范围

| 项目 | 当前支持 | 备注 |
|---|---|---|
| 硬件 | ESP32-C5 N16R8（16 MB flash + 8 MB PSRAM） | 部分内存预算基于该容量 |
| 网络接口 | Wi-Fi STA、W5500 SPI 以太网，或两者并发 | W5500 引脚必须按实际板卡配置 |
| 内置身份 | HIKVISION 摄像机、TP-LINK 路由器、HP 打印机、`linux-419` | 支持运行时覆盖和模板组合 |
| 自定义身份 | `u1`..`u4` 四个槽位 | 可跨品牌组合协议行为，重启生效 |
| 虚拟地址 | 默认接口上 1 个主地址 + 最多 7 个 IPv4 别名 | 同一物理接口上的别名共享 MAC |
| 协议与实现 | Telnet、HTTP、FTP、banner SSH、wolfSSH SSH-2.0 | 支持版本行为档案和多实例 |
| 线行为 | lwIP 与 `stack419` Linux 4.19 定向行为引擎 | 仅 `linux419` 为当前已定义线行为档案 |
| 管理与日志 | 签名 UDP/TCP 控制、认证 TCP 统一事件流、串口恢复 CLI、Web 控制台 | 管理流鉴权但非 TLS 加密 |
| 开发环境 | ESP-IDF **6.1**（锁定组件环境为 6.1.1）、Python 3.11+、Node.js 22+ | Node 仅构建前端时需要 |

## 已知限制

这些限制比功能数量更重要：

- 同一物理接口上的虚拟 IP 共享一个 MAC；不同品牌混用只产生一致性警告，不能被伪装成独立物理设备。
- 基于 `esp_http_server`/lwIP 的厂商 `mp_http_ui` 页面只服务主地址；别名服务依赖 packet-engine 路径。
- 假文件系统当前只读，上传内容不会形成真实持久文件；UDP 应用服务尚未形成完整品牌实现。
- 服务版本档案（如 Apache、OpenSSH）只描述当前共享引擎能提供的差异，不承诺完整复现上游版本或其漏洞。
- 人格时钟与文件时间仍是简化模型，跨虚拟身份可能被时序、共享状态和负载串扰关联。
- 管理通道没有 TLS；公网或非受信链路管理必须额外保护管理地址与传输路径。
- 固件没有因此获得“抗识别”保证。默认配置完成的是行为模拟，不替代差分测试、指纹验证和负载实验。

更完整的人格限制见 [`docs/PERSONAS.md`](docs/PERSONAS.md#当前限制)。

## 最短运行路径

以下流程以“统一通道（管理与事件共用 TCP）”为默认路径。

### 1. 获取源码与子模块

```sh
git clone --recursive https://github.com/SmallStackApple/micropot-c5.git
cd micropot-c5
```

从旧克隆开始时执行 `git submodule update --init --recursive`。wolfSSL 固定在 `third_party/wolfssl` 子模块中，wolfSSH 是托管组件；CMake 配置阶段会检查并应用 wolfSSH 兼容补丁。

### 2. 配置、编译并烧录

先按 ESP-IDF 官方方式激活 **ESP-IDF 6.1** 环境（使 `idf.py` 在 shell 中可用），不要照搬其他机器的个人安装路径。

```sh
idf.py set-target esp32c5
idf.py menuconfig
idf.py build
idf.py -p <串口> flash monitor
```

Windows 示例为 `idf.py -p COM5 flash monitor`，完整步骤见 [`docs/BUILD-WINDOWS.md`](docs/BUILD-WINDOWS.md)。

在 *MicroPot-C5 honeypot* 菜单中至少确认：

1. 网络方式与 Wi-Fi 凭据，或 W5500 的实际 GPIO、IP/DHCP 设置；
2. 管理地址 `mgmt.ip`、控制端口与**非默认 PSK**；
3. 主身份 `persona`；
4. 使用统一通道时保持 `log.unified=true`，无需设置独立采集器地址。

串口正常上线会打印类似信息：

```text
honeypot online at 192.168.1.100
```

`Ctrl+]` 退出 IDF Monitor。管理地址与蜜罐主地址默认分离，注册 Web 设备时填写**管理地址**，测试蜜罐服务时使用蜜罐主地址或别名。

### 3. 启动 PC 管理端

需要 Python 3.11+、FastAPI、Uvicorn，以及用于构建前端一次性的 Node.js 22+。

Linux / macOS：

```sh
cp tools/devices.example.json tools/devices.json
python3 -m pip install -r tools/requirements-web.txt
npm --prefix web ci
npm --prefix web run build
python3 tools/micropot_web.py --no-collector
```

Windows PowerShell 使用 `copy` 代替 `cp`、`python` 代替 `python3`。

打开 `http://127.0.0.1:8080`。先编辑 `tools/devices.json`，或在控制台点击“添加设备”：

- `name`：本地显示名；
- `host` 与 `port`：设备**管理地址和控制端口**（默认示例端口 `55555`）；
- `proto`：`stream`（推荐）；
- `psk`：与设备 `ctl.psk` 一致；
- `logs`：PC 日志根目录。

`--no-collector` 只关闭旧版 UDP/TCP 监听，统一流的接收、回放和 JSONL 写入仍会运行。也可以不加该参数而启用兼容采集监听，详见运维文档。

### 4. 生成第一条可观察事件

在 PC 上对蜜罐主地址运行示例客户端：

```sh
python3 tools/mock_client.py --host 192.168.1.100 --persona camera --mode all
```

随后检查：

- “设备总览”中的在线状态和内存/会话数据；
- 设备的“运行状态”页与“发送测试事件”；
- “事件日志”页和 JSONL/CSV 导出；
- 本地 `logs/micropot-YYYYMMDD.jsonl` 与 `logs/devices/<设备名>/`。

旧固件或 `log.unified=false` 需要独立采集器；命令与多设备 `event_host` 归属规则见 [`docs/OPERATIONS.md`](docs/OPERATIONS.md)。

## Web 控制台

控制台是本地部署的 React + FastAPI 应用，运行时不依赖 CDN 或 Node 进程：

- **设备总览**：在线、会话、归档事件与未归属事件摘要，设备筛选/搜索及状态表。
- **运行状态**：管理快照、CPU/内存/温度/会话、性能历史、地址槽位与最近事件。
- **事件日志**：增量读取、协议与内容筛选、暂停跟随、JSONL/CSV 导出和完整事件详情。
- **槽位与服务**：地址与身份绑定、参考模板、自定义服务、附加槽位和解析后的实例表。
- **系统设置**：日志、性能、网络、凭据配置，部分写入失败保留未保存项，高风险操作需确认。

绑定非回环 Web 地址时必须提供 `--token` 或 `MICROPOT_WEB_TOKEN`。离线部署只需构建好的 `web/dist`、Python 运行依赖及后端源码，不需在运行机上安装 Node。部署和恢复细节见 [`docs/OPERATIONS.md`](docs/OPERATIONS.md#启动-web-控制台)。

## 架构概览

```text
persona（身份 / 服务）       service release catalog（实现 / 版本）
         \                         /
          device slots + listener resolution
                    |
              mp_core / mp_xport
         会话预算、地址绑定、配置与品牌注册
             /                 \
       lwIP sockets          stack419 引擎
            \                 /
        ESP32-C5 Wi-Fi / W5500

mp_log → 认证 TCP 统一流 → micropot_web.py → JSONL / Web API / 告警
                （管理请求与响应共用该连接）

旧版兼容：mp_log → UDP/TCP → log_collector.py
```

协议服务通过 `mp_xport` 运行，品牌数据与协议引擎分离；事件总线不依赖具体协议。细节见 [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)。

## 验证

无需硬件或第三方 Python 包的 PC 测试：

```sh
python -m unittest discover -s test/pc -v
```

完整后端测试（安装测试依赖）与前端测试：

```sh
python -m pip install -r tools/requirements-web-dev.txt
python -m unittest discover -s test/pc -v
npm --prefix web ci
npm --prefix web test
npm --prefix web run build
```

POSIX host 单元测试：

```sh
make -C test/host
```

host 测试需要 GCC、GNU make、POSIX socket 和 OpenSSL，Windows 上建议 WSL2 或 ESP-IDF Docker 镜像。**host、API 或浏览器检查通过都不等于固件射频、指纹或高负载行为通过。**完整的自动化与实机矩阵见 [`docs/TESTING.md`](docs/TESTING.md)。

GitHub Actions 在推送到 `main` 和 Pull Request 时运行 PC Python（3.11 / 3.12）、POSIX host、前端、Chromium、文档链接和 Espressif 官方 action 的 ESP-IDF v6.1.1 固件编译任务，配置位于 [`.github/workflows/ci.yml`](.github/workflows/ci.yml)。文档链接检查也可本地离线执行：`python3 tools/check_docs.py`。

每次 CI 运行会在 **Summary → Artifacts** 保留 14 天下载项：Python/host/Web/文档测试日志与结果、Chromium 报告与多分辨率截图，以及 `firmware-esp32c5-idf-v6.1.1` 固件包。固件包包含 app/bootloader/partition bin、ELF/map、构建与 size 报告、`SHA256SUMS` 和根据实际 `flasher_args.json` 生成的 `flash-command.txt`。

## 仓库结构

| 路径 | 内容 |
|---|---|
| `components/` | 核心、协议引擎、身份、网络、日志与管理组件 |
| `components/brands/` | 品牌行为数据、伪页面/文件与 host key 资源 |
| `main/` | Kconfig、组件依赖与启动顺序 |
| `web/` | React/TypeScript 运维控制台 |
| `tools/` | Web 后端、采集器、签名 CLI、模拟客户端与验证工具 |
| `test/host/` | 无硬件 host 单元测试 |
| `test/pc/` | 后端/协议回归、Web API 测试与离线 UI 夹具 |
| `docs/` | 运维、配置、事件、架构、验证与研究文档 |

## 文档与开发入口

- [文档索引](docs/README.md)（按任务组织的完整入口）
- [运维与部署](docs/OPERATIONS.md)
- [配置参考](docs/CONFIGURATION.md) · [事件参考](docs/EVENTS.md)
- [参与开发](CONTRIBUTING.md) · [安全说明](SECURITY.md)
- [路线图](docs/ROADMAP.md) · [变更记录](CHANGELOG.md)

## 许可证

项目原创内容采用 **MIT + NO CLAUDE License（MITNC-1.0）**，完整文本见 [`LICENSE`](LICENSE)，SPDX 标识为 `LicenseRef-MITNC-1.0`。该许可证不是标准 MIT，包含针对 Anthropic 及其排除方使用范围的具体限制和传导条款。

`third_party/`、ESP-IDF 托管组件和其他第三方文件继续遵循各自的许可证，本仓库许可证不改变其授权。
