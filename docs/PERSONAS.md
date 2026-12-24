# 人格、身份与虚拟设备

MicroPot-C5 把“看起来是谁”拆成几个独立维度：

- **persona（身份）**：品牌、hostname、凭据与参考服务模板；
- **wire profile**：TTL、窗口、ISN、options、RST/ICMP 等 L3/L4 线行为；
- **service releases**：Telnet/HTTP/SSH/FTP 的实现、版本行为与监听端口；
- **地址绑定**：主地址或 `vdev1..7` 选择某个 persona。

品牌不自动决定协议实现，wire profile 也不等于运行某个真实操作系统。配置键语法见 [`CONFIGURATION.md`](CONFIGURATION.md)。

## 内置参考身份

| id | 品牌数据 | 默认定位 | wire 默认方向 |
|---|---|---|---|
| `ipcam-01` | `hikvision_ipcam` | HIKVISION 摄像机登录与设备页面 | 品牌/lwIP 路径或显式覆盖 |
| `router-01` | `tplink_router` | TP-LINK 路由器页面与文案 | 品牌/lwIP 路径或显式覆盖 |
| `printer-01` | `hp_printer` | HP 打印机页面与文案 | 品牌/lwIP 路径或显式覆盖 |
| `linux-419` | `linux_419` | Linux 风格主机、shell 与服务组合 | `linux419` / `stack419` |

内置身份与 `u1`..`u4` 使用同一底层 profile 模型：

- `recommended` 使用各品牌的参考一致组合。
- `minimal` 对嵌入式品牌保留 HTTP，对 Linux 保留 SSH。
- `full` 启用品牌支持的服务，优先 `httpd/sshd` 等实现。
- 显式 `<ns>.on.*`、`.port.*` 或服务 provider 覆盖模板选择；覆盖写入 NVS 并要求重启，不修改共享品牌表。

`linux-419` 组合的是模拟的 Linux 4.19 报文行为、品牌应用页面与协议服务，不是 Linux 内核。版本档案（Apache 2.4.x、OpenSSH 7.9/8.4 等）也只描述共享引擎已实现的差异，不承诺上游全部行为或漏洞。

## 多虚拟地址与共享 MAC

默认接口支持主 IPv4、最多七个 persona 别名和独立管理地址。管理地址不附蜜罐 persona。Wi-Fi 与 W5500 并发时，每个物理接口有各自 IP/MAC，但所有别名仍只在 `net.default` 选定的接口上。

`mp_vif` 响应别名 ARP，并通过 `LWIP_HOOK_IP4_INPUT` 将目标为别名的 IPv4 流量导入 packet engine。监听器按 `(vaddr, port)` 匹配；通配绑定服务主地址。

配置约束：

- `vdevN.ip` 与 `vdevN.persona` 需重启生效，建议别名放在 DHCP 池外。
- 别名当前要求绑定支持 packet engine 的 wire profile（如 `linux419`）。
- `mp_http_ui`（`esp_http_server`/lwIP）只服务主地址，不会自动为别名开启厂商页面。
- 别名共享物理接口 MAC，ARP 和帧源地址遵守物理 NIC 身份。不同品牌组合会产生叙事一致性警告，不自动拒绝。
- FTP PASV 池全局共享、端口固定为 `40021–40024`。

自定义 persona 还可设置主身份物理暴露范围 `uN.net`（`wifi`/`eth`/`both`）和 `uN.wmac`/`uN.emac`。这些只决定主身份的接口暴露与物理 MAC 默认，不会把虚拟别名或管理面搬到另一个接口。全局 `net.wifi_mac`/`net.eth_mac` 优先于 persona 默认。

## 网络线行为与独立状态

stack419 的参数块来自所选 wire profile，ISN 与 ICMP IP-ID 运行状态按虚拟设备分开。listener、已建立 TCB、重传、closed-port RST、ICMP 与 UDP 回复按实际目标地址解析上下文，包括共享 FTP PASV listener 的数据连接。

全局预算（TCB 上限、ring 总量、会话上限、pre-auth 门控）不按身份独立翻倍。某个身份遭遇负载仍可能影响共享资源，这是后续“跨虚拟设备负载串扰与资源隔离”工作的重点之一。

目前 `linux419` 是已定义的线行为 profile。新增 profile 需要参考设备报文、字段差异与 packet/golden 回归，而不是只改 TTL 或窗口常量。

### MAC 与 DHCP hostname

品牌 `mp_brand_meta_t.mac_oui` 指定 OUI。启动时 `mp_net_init()` 将 OUI 与各接口 eFuse 唯一尾字节组合，使不同板卡和物理接口保持区分。Wi-Fi 在禁用时通过 `esp_wifi_set_mac()` 设置，W5500 在启动前通过 `ETH_CMD_S_MAC_ADDR` 设置。

| 品牌 | 默认 OUI | Nmap OUI 前缀识别 | 默认 hostname |
|---|---|---|---|
| `hikvision_ipcam` | `44:19:B6` | Hangzhou Hikvision | `IPCAM-01` |
| `tplink_router` | `00:1D:0F` | TP-Link Technologies | `TP-LINK_WR841N` |
| `hp_printer` | `00:01:E6` | Hewlett Packard | `HP-LaserJet-M428` |
| `linux_419` | `00:E0:4C` | Realtek | `linux` |

`net.wifi_mac`/`net.eth_mac` 覆盖对应物理接口，`net.mac` 是默认接口旧键；`net.hostname` 覆盖 DHCP 名称。MAC 第一字节必须为偶数（单播），并发接口不得共享 MAC。任何身份模拟都只能在你拥有或获授权的网络中进行。

## 行为一致性细节

- Telnet 协商回显：用户名和 shell 命令可见，密码不回显。
- `reboot` / `shutdown` 返回品牌文本，短暂停留后以 `reason:"reboot"` 关闭。
- shell `ifconfig` 看到的 MAC 与物理接口设置保持一致；别名共享接口 MAC 是明确模型。
- HTTP `Server` 和错误页地址签名来自当前行为数据。
- 会话超预算时 listener 接受后立即关闭并记录 `svc.overload`，避免无界分配。

## `linux-419` 线行为

`linux-419` 选择 `linux_419` 品牌、默认 hostname `linux` 与 `linux419` wire profile。`mp_stack419` 使用 lwIP raw PCB 在 lwIP 协议栈前处理相关 TCP、UDP、ICMP 报文：

- ISN 参考 `secure_tcp_sequence_number` 的 SipHash-2-4 与四元组/时钟结构；
- SYN-ACK options 参考 `tcp_options_write`（目标参考如 `MSS|NNS|NW`）；
- LISTEN 探针与 closed reset 参考 `tcp_rcv_state_process`、`tcp_v4_send_reset`；
- ICMP echo 与端口不可达参考 `icmp.c`；
- 默认参数针对通用 `Fingerprint Linux 4.19` 参考项（时间戳关闭、IP-ID 0、窗口 64240、TTL 64、DF）。

内置精简 TCP 状态机负责握手、序号/ACK、延迟 ACK、重传、FIN/RST 和 TIME_WAIT，应用服务通过 `s419` transport 复用。Nmap 结果受版本、权限、路由时延、网络路径和并行探针影响；应报告实测命令与结果，不把默认参数等同“不可识别”。

## Linux 风格应用与文件系统

- **Telnet**：bash 风格交互、真实 cwd、`ls/cd/cat/grep`、动态 `ifconfig/ip/route`、内置 `ps/df/free/ss/netstat` 和 `wget/curl` URL 采集事件。
- **HTTP**：Apache 风格页面、`It works!` 默认首页、错误文档和签名、keep-alive、缺 Host 返回 400、静态内容 POST/TRACE 返回 405（以当前行为表为准）。
- **SSH**：wolfSSH 提供真实 SSH-2.0 加密与认证流程，banner 为 `SSH-2.0-OpenSSH_7.9p1` 配置值；支持稳定 RSA-2048 与 ECDSA P-256 host key、密码捕获和认证后 shell。它不是运行上游 OpenSSH 二进制。
- **FTP**：vsftpd 风格问候与命令响应，只读 RETR/LIST 与 PASV 数据通道，记录 `ftp.login_attempt`、`ftp.download`；负载超限时按策略返回 421。
- **伪文件系统**：包含 `/etc/passwd`、`/etc/shadow`、SSH 配置、`/proc/*`、认证日志样例与 shell 历史等静态树。`storage` 分区的可写 overlay 是后续工作。

## 当前限制

- **共享身份与关联风险**：所有同 NIC 别名共享 MAC；人格时钟为基础时间加 uptime，文件时间与多个主机状态仍可能表现漂移。
- **模板与状态共享**：只读伪文件系统是 provider 全局模板；多个身份使用 Linux provider 时可共享 hostname/文件/`shadow` 模板内容，但认证与事件归属按 persona 区分。
- **实例隔离有限**：每个真实 `sshd` 实例可有独立 wolfSSH context、协议标识与 host-key 设置，但 KEX 串行锁、pre-auth 上限、PASV 池和内存/TCB 预算仍共享。
- **监听与重绑定**：标记 `needs_reboot` 的变更需要重启，当前没有通用的在线 unlisten/drain 后全量重建流程。
- **协议边界**：厂商 `mp_http_ui` 只服务主地址且不继承 stack419 指纹；UDP 应用服务未完成；FTP PASV 不是系统临时端口分配。
- **日志风险**：UDP 旧版日志不能发现静默死掉的采集器；管理流有离线 ring，但 ring 容量和 SPIFFS 故障仍限制可回放数量。

实机验证命令与判据见 [`TESTING.md`](TESTING.md)，研究查新与跨层矛盾建议见 [`NOVELTY-SEARCH-2026.md`](NOVELTY-SEARCH-2026.md)。
