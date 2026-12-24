# 运维与部署

本文说明 MicroPot-C5 的日常启动、设备注册、管理、Web 使用与恢复。参数细节分别见 [`CONFIGURATION.md`](CONFIGURATION.md) 与 [`EVENTS.md`](EVENTS.md)，Windows 原生流程见 [`BUILD-WINDOWS.md`](BUILD-WINDOWS.md)。

## 部署边界与非隔离网络

MicroPot-C5 不是只能在隔离网络运行的设备。它可以部署在实验网络、企业/校园内部欺骗区、自有边界 NAT 后，或其他你获得明确授权的网络中。是否需要“隔离”取决于威胁模型、管理和测试目的，而不是蜜罐协议的基本要求。

### 管理面与蜜罐面分开

- **蜜罐地址**：主 IP 与 `vdev` 别名，用于接受外部连接和产生事件。
- **管理地址**：`mgmt.ip` 与 `ctl.port`，用于签名管理、状态读取和统一事件订阅。默认管理端口示例为 `55555`。
- **Web 控制台**：PC 上的管理界面，默认 `127.0.0.1:8080`。它能写 NVS、重启和清除设备，不应作为公开站点直接暴露。

在非隔离环境中，公网端口映射、NAT 或安全组只应发布需要被交互的蜜罐服务端口。管理 IP、串口、旧版采集端口和 Web 端口不应被同一映射规则一并暴露。

### 管理通道为什么需要额外保护

签名控制与统一流使用 HMAC-SHA256 验证身份与报文，但不提供 TLS 加密。它适合受控二层链路或受保护隧道，不应被误称为端到端加密管理。

跨 WAN、办公网不可信段落或互联网远程管理时：

1. 优先让 PC 通过 WireGuard、SSH 端口转发或等效受信隧道访问管理地址；
2. 给每台设备使用独立、高强度 PSK，替换默认 `change-me`；
3. 配置 `ctl.admin` 限定允许管理来源，不把 `0.0.0.0` 当默认开放设置；
4. Web 绑定非回环地址时设置 `MICROPOT_WEB_TOKEN` 或 `--token`，并只在可信用户范围内开放。

### 其他部署检查

- 确认网络运营方、宿主机器或云厂商允许蜜罐、模拟 MAC/hostname 和登录页面。
- 捕获的凭据、会话和来源 IP 属于敏感数据，设置文件权限、访问人、保留期和脱敏流程。
- 按部署目的审查出站策略与路由。不要仅因为“蜜罐在公网”就放任其访问第三方基础设施。
- 监控连接会话、TCB、wolfSSL、队列和丢弃指标，资源预算不等于无限的公网抗 DoS 能力。
- 主动测试（Hydra、爆破、洪泛、Nmap 激进探针）与正常蜜罐被动接收应区分：主动测试只对自有、受控目标执行。

## 网络拓扑与接口

Wi-Fi 和 W5500 可以单独或并发工作。至少有一个编译并启用的接口；默认接口必须存在。虚拟地址与管理别名只位于默认接口上。

常用模式：

| 模式 | 配置要点 | 典型效果 |
|---|---|---|
| Wi-Fi 主身份 | `net.wifi_on=true`、`net.default=wifi`、`net.scope=default` | 最简部署，主身份只从 Wi-Fi 提供 |
| 双网口并发 | 两者编译并启用，选择 `net.default` | 两个物理 IP 有各自接口状态，但别名仍在默认接口 |
| 主身份双接口暴露 | `net.scope=both` 且两接口可用 | 两个物理主 IP 提供主身份，别名不因此复制 |
| W5500 默认 | `net.default=w5500` | 虚拟别名和管理别名随默认接口绑定到以太网 |

详细键表、MAC 覆盖优先级、ARP/源接口和引脚说明见 [`CONFIGURATION.md`](CONFIGURATION.md#网络接口与-w5500)。任何网络修改后都应同时验证 `status` 中的接口状态、串口启动行、管理可达性和蜜罐服务可达性，不能只看获得 IP 就判断完成。

## 设备首次上线

1. 在 `menuconfig` 设置网络、管理地址/PSK 和主身份；若使用 W5500，填写实际 SPI/INT/RST GPIO。
2. 编译烧录并打开 monitor。等待 `honeypot online at <IP>` 或串口 `status` 中的接口上线信息。
3. 用 ping（网络允许时）与单一 TCP 服务测试主地址可达性。
4. 使用签名客户端测试管理地址：

```sh
python3 tools/micropotctl.py --host <管理IP> --psk <PSK> status
```

5. 串口出现默认 PSK 警告时，先用 `set ctl.psk <新PSK>` 或通过 Web 保存新 PSK。修改后立即使用新 PSK 验证，避免只有旧管理端仍保存旧值。

## 统一通道（推荐）

默认 `log.unified=true` 时，PC 与设备通过同一个管理地址/端口维持认证 TCP 连接：管理请求响应和结构化事件共用连接，响应按请求 ID 配对，事件按 `evt` 分流。

- Web 注册项使用 `"proto": "stream"`，`host`/`port` 为管理端点。
- PSK 必须等于设备 `ctl.psk`。
- 不需要配置独立日志端口、采集器 IP 或 `event_host`。
- 每台设备只有一个活跃事件订阅者。其他签名管理客户端仍可用普通 UDP/TCP 单次请求；UDP 本身不能订阅事件。
- 订阅失败或 `log.unified=false` 时不会静默写错日志，应检查 `status.log_unified` 与 `status.log_stream`。

### PC 注册表

`tools/devices.json` 示例：

```json
{
  "devices": [
    {
      "name": "hik-cam",
      "host": "192.168.1.15",
      "port": 55555,
      "proto": "stream",
      "psk": "${MICROPOT_PSK_HIK}",
      "logs": "logs"
    }
  ]
}
```

环境变量 PSK 只在 Web 服务进程的环境中展开，磁盘注册表保留变量名。`tools/devices.json` 已被 git 忽略，但仍不应明文共享。

可以直接编辑文件，也可以在 Web 点击“添加设备”。添加设备需要名称（1–32 位字母、数字、点、下划线或连字符）、管理地址、端口、模式和 PSK。`event_host` 只用于旧版多设备日志归属。

## 启动 Web 控制台

### 标准运行

```sh
python3 -m pip install -r tools/requirements-web.txt
npm --prefix web ci
npm --prefix web run build
python3 tools/micropot_web.py --no-collector
```

默认地址：`http://127.0.0.1:8080`。

常用选项：

| 选项 | 默认与用途 |
|---|---|
| `--bind` / `--port` | `127.0.0.1` / `8080`；非回环 bind 必须配 token |
| `--token` | API 访问口令，也可用 `MICROPOT_WEB_TOKEN` |
| `--config` | 注册表路径，默认 `tools/devices.json` |
| `--poll-interval` | `1/2/5/10` 秒，默认 `2`；也受 `MICROPOT_POLL_INTERVAL` 控制 |
| `--no-collector` | 关闭内嵌旧版 UDP/TCP 监听；统一流仍正常归档 |
| `--log-dir` | JSONL 根目录，默认 `logs` |
| `--static-dir` | 前端产物目录，默认 `web/dist` |
| `--collect-host/port/proto` | 内嵌旧版采集监听参数，默认 `0.0.0.0:9999`、`both` |

页面右上“刷新”下拉框也可切换 1、2、5、10 秒轮询。修改后通过 `/api/settings/poll` 立即更新当前 Python 进程的轮询间隔，不写设备 NVS 或本地配置文件；重启服务后恢复启动参数或环境变量的设置。

### 局域网访问 Web

```sh
MICROPOT_WEB_TOKEN='<强口令>' python3 tools/micropot_web.py --bind 0.0.0.0
```

PowerShell：

```powershell
$env:MICROPOT_WEB_TOKEN = '<强口令>'
python tools\micropot_web.py --bind 0.0.0.0
```

非回环 bind 缺 token 会拒绝启动。浏览器首次验证后只把口令保存在当前会话。通过不可信网络访问 Web 同样建议套 SSH 转发或 HTTPS 反向代理，因为 Uvicorn 默认本身没有在这里配置 TLS。

### 离线或构建与运行分离

前端可以在开发机构建，把 `web/dist` 与后端源码放到运行机。运行机只需 Python 依赖，不需要 Node：

```sh
python3 tools/micropot_web.py --static-dir /path/to/web/dist
```

生产环境前后端来自同一提交。若根路径返回 404 或静态资源 404，先确认 `web/dist/index.html` 与 assets 存在、`--static-dir` 路径正确，必要时重新 `npm --prefix web run build`。`/api/` 未知路径不会回退到 SPA 页面。

### 本地开发模式

Python 后端在 `127.0.0.1:8080` 运行时，前端开发服务器把 `/api` 代理过去：

```sh
npm --prefix web run dev
```

默认 Vite 地址为 `http://127.0.0.1:5173`。离线界面评审可使用合成数据夹具，不会读取真实注册表：

```sh
python test/pc/serve_web_review.py
# http://127.0.0.1:8086
```

## Web 日常使用

### 设备总览

- 顶部摘要显示在线数、活动会话、归档事件和未归属事件。
- 设备表显示名称/地址、状态、固件、会话、可用内存、运行时间和最后在线时间。
- 顶部筛选“全部/在线/离线”，搜索框匹配名称或 IP。
- 点击设备名进入该设备；侧边栏可直接切换已注册设备。

### 运行状态

设备页四个标签为“运行状态”“事件日志”“槽位与服务”“系统设置”。页头显示在线状态、协议管理端点、固件版本与最后在线时间。

常用操作位于“运行状态”顶部：

- **读取快照**：立即请求一次管理 `status`；
- **发送测试事件**：发送 `log.test`，验证当前统一流和归档链路；
- **读取任务快照**：按需读取 FreeRTOS 任务状态、优先级、栈水位与运行时间；
- **配置参数**：跳转系统设置。

设备离线时保留最后一次成功快照，不把它当作实时健康数据。轮询连续失败会被标记离线，错误原因显示在页面提示中。性能图表来自 `system.perf` 历史；修改“回报间隔”立即作用于设备采样器。

### 事件日志

- 可选择最新或指定日志文件、协议，搜索事件名、IP、persona 或数据内容。
- “暂停跟随”停止浏览器定时增量读取，手动刷新按钮仍可用。
- 行内“查看详情”打开完整 JSON，包含会话/序号等元数据。
- “导出 JSONL”与“导出 CSV”导出所选整个文件，不受浏览器 2,000 条显示窗口限制。
- 浏览器只在新行完整写入后推进 byte cursor；换午夜文件时自动从正确文件重新读取。

### 槽位与服务、系统设置

槽位页先列出主设备与已配置 `vdev` 的地址、身份和解析服务数量，再显示各命名空间参数。“解析后的服务实例”表展示设备最终组合，而不仅是原始输入键。

系统设置按日志、性能、网络、管理和全部参数分组。修改项标记蓝点并显示待保存数量：

1. 点击“保存配置”后逐项写入；
2. 若中途失败，已写入项不会回滚，未保存项留在页面；修正后可继续保存；
3. 成功后显示重启提示。网络、槽位、服务与大部分身份参数只有重启后才改变监听。

“重启设备”需要确认；“清除运行时配置”和“移除注册设备”需要输入完整设备名。移除注册设备只删除 PC 注册项，设备 NVS 与已有日志文件保留；清除运行时配置会删除设备 NVS 覆盖并可能改变管理地址/PSK，之后需通过串口重新确认连接参数。

## 独立采集与旧固件

旧固件或 `log.unified=false` 使用 `log.host`、`log.port` 和 `log.tcp` 指向采集器。只采集可运行：

```sh
python3 tools/log_collector.py --host 0.0.0.0 --port 9999 --proto both
```

或让 Web 内嵌采集器监听，再用注册表 `proto=udp` / `tcp` 管理。旧版模式下：

- 多台设备必须给每个注册项设置正确 `event_host`（设备用于发日志的源 IP），以便区分同名管理地址之外的多台节点；
- 单一节点时，不能明确匹配来源的旧版事件可回退归属；多节点无法消歧则计入 `unmatched`；
- 独立 `log_collector.py` 不写 Web 内置采集器那种按设备拆分目录；使用其 `--out` 或默认目录配置管理文件；
- 外部独立采集器与 Web 分开运行时，Web 加 `--no-collector`，并在注册项 `logs` 或 `--log-dir` 指向对应日志目录。

UDP 日志不会确认接收方在线，静默丢失需看设备重传/丢弃和 UDP 语义而非 `log_stream`。TCP 与统一流配合 SPIFFS ring 可以在断开后按顺序回放。

## 串口 CLI 与恢复

串口是本地救援路径，不依赖管理 IP 或 HMAC。执行 `help` 查看当前固件支持的命令。

- `status`：接口、IP/MAC、管理状态、运行水位与监听信息；
- `list [prefix] [--overrides]`：查看配置，`*` 表示 NVS 覆盖，`[reboot]` 表示需重启；
- `set KEY VALUE` / `unset KEY`：修改或删除运行时覆盖；秘密值不会写入命令历史；
- `schema [prefix]`：分页读取元数据；`personas` / `services` / `instances`：查看身份与解析服务；
- `logstats` / `logtest`：本地日志队列状态与测试事件（对应远程命令 `log.stats` / `log.test`）；
- `reboot`：重启并应用重启生效配置。

编辑支持方向键、Home/End、Ctrl-A/E/U/K/W、Tab 补全与 Up/Down 历史，最多保留 32 条内存历史，输入上限 255 字节。超长行会丢弃直到 Enter/Ctrl-C，不会执行截断后的命令。

终端兼容问题可执行 `terminal plain` 关闭 ANSI 重绘，或 `terminal ansi` 强制完整模式；`quiet on` 只暂停串口事件/日志显示，不影响远端日志。`Ctrl-L` 清屏并重绘。

### 管理地址或 PSK 丢失

1. 通过物理串口打开 CLI，执行 `status` 和 `list ctl. --overrides`。
2. 确认接口 IP、管理 `mgmt.ip`、`ctl.port` 与网络接口状态；检查 IP 是否与默认 DHCP/其他主机冲突。
3. 必要时用 `set ctl.psk <新PSK>`、`set ctl.admin <来源>` 更新，并按要求 `reboot`。
4. 若网络配置错误，可 `unset` 对应键恢复 Kconfig 默认值后重启。不要用“清除全部配置”作为第一步，因为它可能同时改变管理地址、PSK 和网络接口。

## 日志可靠性与常见排障

| 症状 | 优先检查 |
|---|---|
| Web 显示设备离线，但串口已上线 | 注册 `host` 是否误填蜜罐别名而非管理地址；`mgmt.ip`、管理端口、路由和 `ctl.admin` |
| 管理命令成功但没有事件 | `log.unified` 与 `status.log_stream`；注册 `proto` 是否 `stream`；点击“发送测试事件” |
| `stream` 订阅失败 | 另一客户端已占用唯一事件订阅；或设备 `log.unified=false` |
| 统一流断开很久后事件不连续 | 检查 SPIFFS ring 是否配置/可写、离线事件是否超过 ring 容量、启动后是否触发回放 |
| 旧版多设备日志归属错误 | 检查每台 `event_host` 是否等于真实源 IP；不要用事件内部可伪造 `sip` 代替归属依据 |
| `unmatched` 增长 | 旧版采集收到无法明确对应的源 IP；统一流正常归属不应增加它 |
| 配置保存部分失败 | 看错误中已完成数量；未保存项保留，修正失败键后再次保存，不要重复盲写 |
| 配置保存但不生效 | 是否 `needs_reboot`；Web 是否已出现“重启后生效”提示 |
| 保存 PSK 后掉线 | PC 注册表仍是旧 PSK；更新注册项并确认没有另一管理端继续使用旧值 |
| 页面 404 / 白屏 | `web/dist/index.html` 是否存在，前后端是否同一 checkout 构建；浏览器控制台资源错误 |
| 串口出现 ANSI 残片 | 使用 `terminal plain`，或换支持 VT 的 Windows Terminal/IDF Monitor |

需要深入事件可靠性时阅读 [`EVENTS.md`](EVENTS.md#日志文件与旧版兼容) 和 [`EVENTS.md`](EVENTS.md#管理流回放与归属)。验证流程见 [`TESTING.md`](TESTING.md)。
