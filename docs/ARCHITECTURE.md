# 系统架构

MicroPot-C5 由 ESP32-C5 固件、PC 管理/采集服务和本地 Web 控制台组成。设计目标是让应用协议、品牌行为和网络线行为可组合，同时用统一资源预算避免单身份或多虚拟设备拖垮 MCU。

本文描述内部结构与数据流。首次运行见 [`../README.md`](../README.md)，配置和事件字段分别见 [`CONFIGURATION.md`](CONFIGURATION.md) 与 [`EVENTS.md`](EVENTS.md)。

## 核心不变量

- **协议服务不硬编码品牌。** 厂商字符串、页面、文件树和凭据文案放在品牌行为表；服务通过 `mp_brand_behavior(brand, "proto")` 查找行为。
- **事件总线不理解协议。** 服务用 `mp_evt_begin/str/int/bool/send` 构造事件，`mp_log` 负责队列、传输和离线 ring，不判断 Telnet/HTTP 等字段。
- **网络栈选择属于 wire profile。** persona 的品牌/hostname/服务选择与 L3/L4 wire profile 分离；同一个应用服务可运行在 `lwip` 或 `s419` transport 上（前提是 provider 支持）。
- **预算是全局的。** 会话、TCB、内存和 SSH pre-auth 限制在跨 persona、跨 listener 的洪泛下仍限制总消耗，而不是给每个虚拟 IP 单独承诺容量。

## 分层与组件

```text
                       +-------------------------+
persona / slot 配置 -->|         mp_core         |
                       | registry + mp_xport     |
                       | budgets + vdev + cfg    |
                       +------------+------------+
                                    |
          +-------------------------+----------------------+
          |                                                |
  brand modules (data + hooks)                     mp_xport backends
  cam / router / printer / linux419               lwip / s419
  custom u1..u4                                            |
                                                           +--> Wi-Fi / W5500
  mp_telnet / mp_http_ui / mp_ssh_banner / mp_apache
  mp_ssh_server / mp_ftpd / mp_linuxsh / mp_linuxfs
  mp_stack419 (raw-PCB TCP/IP behaviour)

 services --> mp_log event bus --auth TCP stream--> PC web service / journals
                          \----legacy UDP/TCP----> log_collector.py
```

| 路径 | 职责 |
|---|---|
| `components/mp_core` | 服务注册与版本目录、persona overlay、自定义模板、传输抽象、会话预算、虚拟地址分流与 listener 匹配 |
| `components/mp_stack419` | Linux 4.19 定向 TCP/IP 报文引擎、mini TCP 状态机、per-persona 参数和 per-vdev ISN/IP-ID 状态 |
| `components/mp_cfg` | 类型/范围校验、schema 元数据、NVS 持久化、变更回调和 `needs_reboot` 语义 |
| `components/mp_ctl` / `mp_cli` | 签名 UDP/TCP 管理、认证 TCP 流复用，以及本地串口救援 CLI |
| `components/mp_log` | 有界事件队列、管理流 sink、旧 UDP/TCP sink、SPIFFS 离线 ring 与回放、boot 序号 |
| `components/mp_perf` | 统一健康采样、串口状态摘要、`status`/`system.perf` 指标和阈值告警 |
| `components/mp_net` | Wi-Fi、W5500、netif/MAC/IP 状态、默认路由、scope 和双接口源地址选择 |
| `components/mp_xport` 所在核心代码 | 对服务暴露统一 connection/listener 操作和后端选择 |
| `components/mp_telnet`、`mp_http_ui`、`mp_ssh_banner` | Telnet、厂商 HTTP 管理页面、banner-only SSH 解释器 |
| `components/mp_apache`、`mp_ssh_server`、`mp_ftpd` | 可复用 Apache HTTP、wolfSSH SSH-2.0、FTP 协议实现 |
| `components/mp_linuxsh`、`mp_linuxfs`、`mp_linekit` | Linux 风格 shell、只读伪文件系统与行协议/编辑辅助 |
| `components/brands/mp_brand_*` | HIKVISION、TP-LINK、HP、Linux 品牌行为表及配套文件/页面/密钥资源 |
| `main/` | Kconfig、组件依赖、注册表装配和启动顺序 |
| `web/` | React 19 + TypeScript + Vite 控制台，TanStack Query、React Router、按需 Recharts |
| `tools/micropot_web_app/` | FastAPI 管理/采集服务、持久注册表、轮询、统一流、告警和 JSONL 日志访问 |
| `test/host`、`test/pc` | POSIX host 测试、离线 PC/HTTP/协议回归及合成数据 UI 检查 |

## 传输与多地址数据通路

### `mp_xport`

通用协议服务不直接操作 socket，而使用 `mp_conn_t` 的 `recv`/`send`/`shutdown`/`release` 操作和 listener 注册接口。两个后端为：

- **`lwip`**：BSD socket over lwIP。厂商 `mp_http_ui` 及当前兼容日志 socket 也使用 lwIP 路径。
- **`s419`**：连接 `stack419` 的原始 TCP/IP 引擎。服务代码通过相同 transport 接口运行，因此不需要知道报文由哪个栈处理。

**例外：** `mp_http_ui` 使用 `esp_http_server`，只服务主地址，不继承 stack419 线行为覆盖。品牌 HTTP 的其他实现如 `mp_apache` 可通过 `mp_xport` 在相应后端运行。

监听以 `(vaddr, port)` 匹配：通配绑定服务主地址，显式地址绑定只服务对应虚拟地址。双接口并发时，监听的默认接口绑定与 netif 选择保证报文不从错误物理接口发出。

### 别名进入 packet engine

默认接口可配置主 IPv4、`vdev1..7` 与专用管理地址，均共享默认接口 MAC：

1. `mp_vif` 对别名 IP 回答 ARP。
2. esp-lwIP `LWIP_HOOK_IP4_INPUT` 在普通 lwIP “非本机地址丢弃”之前把送往别名的 IPv4 包导入引擎。
3. 引擎根据目的 IP、profile 与 listener 决定回复或交给服务实例。
4. 回复使用相应地址/wire context；同一物理接口的报文以太网源 MAC 仍受 Wi-Fi STA/W5500 单 MAC 约束。

管理地址是单独保留的地址，不挂蜜罐 persona，避免公开管理端口被误当作设备服务。网络接口与 MAC 优先级见 [`CONFIGURATION.md`](CONFIGURATION.md)。

## stack419 线行为边界

`mp_stack419` 用 lwIP raw PCBs 在 lwIP TCP/UDP/ICMP 处理之前截获相应流量，自行构造完整 IP 报文并经 IP_HDRINCL 路径发送：

- ISN 参考 Linux `secure_tcp_sequence_number` 的 SipHash 思路与四元组/时钟输入；
- SYN-ACK options、MSS/window、TTL/DF 等按参数块生成；
- LISTEN/closed-port RST、重传、FIN、TIME_WAIT 和 ICMP 响应由简化状态机驱动；
- ARP、Wi-Fi/W5500 管理以及 logger 自己的出站 socket 仍由 lwIP/接口层处理。

目标是模拟 Linux 4.19 类行为并针对 `nmap-os-db` 特定参考记录调整默认参数，**不是运行 Linux 4.19 内核，也不承诺所有 Nmap 版本、探针或工具都给出“真实 4.19 主机”结论**。目前定义并重点维护的线行为档案为 `linux419`；新增档案需要参考数据和报文回归，不能只改几个 TTL 常量。详见 [`PERSONAS.md`](PERSONAS.md)。

## 配置、管理与事件链路

### 配置写入

`mp_cfg` 注册键的默认值、类型、范围、权限与 schema 元数据。写入经过解析和验证后进入 NVS 命名空间 `mpc`，产生 `proto="system"`、`evt="config"` 的审计事件（显示标签 `system.config`）；包含秘密的键在 list/schema 输出和日志中遮罩。

- live 键调用 `on_change` 后立即生效，例如 `perf.int_ms` 唤醒采样器。
- `needs_reboot` 键只持久化，重启时重新物化 listener、netif 或身份；不保证回滚整组配置。

### PC 管理服务

入口脚本 `tools/micropot_web.py` 解析 CLI 参数并启动 Uvicorn，核心位于 `tools/micropot_web_app/`：

| 文件 | 责任 |
|---|---|
| `app.py` | lifespan、token 认证、请求体上限、同源写检查、安全响应头、API 与 SPA 静态文件 |
| `store.py` | `devices.json` 注册表、环境变量 PSK、脱敏状态、告警、设备命令锁与运行时状态 |
| `poller.py` | 每设备独立轮询任务；阻塞管理调用在线程执行，同设备命令串行；连续两次失败标离线并保留快照 |
| `stream.py` | 每 `stream` 设备一条持久认证连接；唯一 reader 按 ID 分发响应、按 `evt` 分发事件，串行写与重连失败唤醒 |
| `journals.py` | JSONL 游标/完整行边界、性能历史、文件列表和流式 JSONL/CSV 导出 |
| `schemas.py` | API 输入模型与字段约束 |

浏览器只通过 HTTP API 访问缓存状态和显式管理操作：

- `/api/state` 与轮询间隔设置；
- `/api/devices` 注册项增删；
- `/api/dev/<name>/{status,slots,cfg,perf,logs,export,cmd,tasks}`；
- 其他兼容 API 以 `/api/openapi.json` 为准。

`X-Token` 是默认鉴权头，兼容查询 token。配置写在前端逐键发出，因此能精确报告部分成功并保留剩余草稿；后端不伪造“整组原子回滚”。设备离线、轮询错误和 API 错误分别保留，不把旧快照渲染成实时成功。

### 事件与可靠性

服务事件先进入 `mp_log` 有界队列。统一模式下 logger 通过管理流发送；没有活跃订阅者或发送失败时，事件进入离线 ring。新订阅成功后产生 `proto="system"`、`evt="log.stream"` 的事件，并按顺序回放旧数据，回放帧标 `replay:true`。

PC 按注册设备身份写设备目录，统一流不依赖事件的 `sip` 判断归属。旧 UDP/TCP 模式仍可用，但 UDP 无连接确认、多源归属有歧义，设计取舍见 [`EVENTS.md`](EVENTS.md)。

## 启动顺序

`main/micropot_main.c` 的高层顺序：

1. 初始化 NVS 与 `mp_cfg`，注册配置键；处理 NVS 空间/版本异常。
2. 注册品牌与 wire profile，物化 `u1..u4` 自定义模板及其覆盖/provider/fingerprint 配置，解析主 persona 与虚拟设备表。
3. 根据主品牌应用 OUI/hostname，`mp_net_init()` 启动 Wi-Fi 与/或 W5500；主监听绑定默认接口或 `both` scope。
4. 安装 `mp_vif` 别名输入分流和 `mp_log`（boot 计数、队列、logger 任务）。
5. 解析 persona wire 参数并初始化引用 profile，设置 per-vdev 指纹状态，注册服务配置并启动服务实例。
6. 等待主网络地址可用，产生 `net.up` 与服务启动事件。
7. 启动专用管理服务与串口 CLI，报告虚拟地址和身份组合的一致性警告。
8. 启动 `mp_perf`；仅当编译启用时启动可选链路探测任务。

事件 schema 见 [`EVENTS.md`](EVENTS.md)，修改扩展点见 [`EXTENDING.md`](EXTENDING.md)。
