# 配置参考

MicroPot-C5 的配置分为编译时默认值与 NVS 运行时覆盖。运行时有效值优先于 Kconfig 默认值；带 `needs_reboot` 标记的键会写入 NVS，但在下次启动后才应用。`perf.int_ms` 等 live 键立即生效。

## 配置方式

- **menuconfig**：首次安装板级网络、串口、默认身份与编译功能。敏感值也会进入本地 `sdkconfig`，不要提交到版本控制。
- **Web 系统设置 / 槽位与服务**：读取 `schema` 分页结果，字段显示中文用途与原始键名。保存按键顺序执行，发生部分失败时已成功项不会回滚，未保存项保留在编辑器中。
- **串口 CLI**：本地恢复路径，使用 HMAC 之外的物理串口访问。常用命令：`help`、`status`、`list [prefix] [--overrides]`、`schema`、`set`、`get`、`unset`、`personas`、`services`、`instances`、`preset`、`reboot`。
- **签名控制客户端**：`tools/micropotctl.py`，适合远程与脚本操作。

```sh
python3 tools/micropotctl.py --host <管理IP> --psk <PSK> status
python3 tools/micropotctl.py --host <管理IP> --psk <PSK> schema cam. 0
python3 tools/micropotctl.py --host <管理IP> --psk <PSK> set cam.port.http 8080
```

`schema`、`personas`、`services`、`instances` 和 `tasks` 等分页命令返回 `items` 与 `next`；非零 `next` 需要作为下一页偏移继续请求。旧 `list` 默认只返回全局键以避免旧客户端缓冲溢出，使用 `list cam.` 查看具体命名空间。

## 生效语义

| 立即生效示例 | 重启后生效示例 |
|---|---|
| `log.console`、`perf.int_ms`、`perf.heap_kb`、`perf.psram_kb`、`perf.temp_warn_c` | `wifi.ssid`、`wifi.pass`、`net.*` 接口/MAC/hostname 键 |
| `cred.root`、`cred.admin`（修改后重新哈希） | `persona`（空字符串恢复编译默认） |
| `ctl.psk`、`ctl.admin` | 端口键、`mgmt.ip`、`ctl.port` |
| `ssh.preauth_max`（1–8） | `vdev1..7.ip/persona`、`log.host`、`log.port`、`log.tcp` |
| `sess.idle_s`（`0` 为不设应用空闲超时） | 日志队列/SPIFFS、`stack.*`、persona 覆盖与自定义模板 |

`stack.rx_cap` 会改变 TCP 通告窗口并影响指纹，不应只把它当作性能参数。保存配置后，Web 会明确提示哪些后续操作需要重启。设备重启会断开管理流与蜜罐会话，但 JSONL 日志文件保留。

## 网络接口与 W5500

固件可只编 Wi-Fi、只编 W5500，或同时编译两者。两个物理接口并发时不能共享 IP 或 MAC。别名与管理地址只在默认接口上工作。

| 键 | 值 / 含义 |
|---|---|
| `net.wifi_on` / `net.eth_on` | 启用已编译的接口支持，bool |
| `net.default` | `wifi` 或 `w5500`，决定默认路由、别名载体与旧配置读取 |
| `net.scope` | `default`（仅默认接口主身份）或 `both`（两个物理 IP 均提供主身份） |
| `net.wifi_mac` / `net.eth_mac` | 按物理接口完整 MAC 覆盖，空字符串为不用覆盖 |
| `net.mac` | 兼容键，仅覆盖默认接口 |
| `net.hostname` | DHCP 主机名覆盖 |
| `net.wifi_mac` 与 persona MAC | 全局接口键优先于 `<ns>.wmac` / `<ns>.emac` |

`default` scope 使用 lwIP netif 绑定，DHCP 续租不需重建监听。`both` scope 让 stack419 同时识别两个主地址，并按入站接口源地址回复；它不会创建第二个人格。虚拟地址和管理别名不随 `both` 扩展到另一接口。

W5500 引脚是 Kconfig 板级参数，默认 GPIO 只是接线示例：SPI host `1`（`SPI2_HOST`），默认示例 SCLK 6、MISO 5、MOSI 7、CS 4、INT 3、RST 2、20 MHz。INT 为 `-1` 时采用轮询，RST 为 `-1` 表示无软件复位。逻辑电平 3.3V，共地并按模块要求供电。默认接口无链路或收到报文时应检查 DHCP、静态网关、SPI 速率与 GPIO 冲突。

## 身份、地址与网络线行为

身份配置包含四个不同层次：

1. **persona**：品牌、默认凭据、hostname、身份文案与参考服务模板。
2. **wire profile**：L3/L4 报文参数与行为。`persona` 与 `wire` 可以独立选择。
3. **虚拟地址绑定**：主地址加 `vdev1..7` 的 IP 与 persona。
4. **服务实例**：实现 ID、版本和监听端口，由跨品牌目录解析。

内置身份及命名空间：

| 命名空间 | 身份 id | 默认定位 |
|---|---|---|
| `cam` | `ipcam-01` | HIKVISION 摄像机参考配置 |
| `rtr` | `router-01` | TP-LINK 路由器参考配置 |
| `prt` | `printer-01` | HP 打印机参考配置 |
| `lnx` | `linux-419` | Linux 4.19 行为与 Apache/OpenSSH/vsftpd 档案 |

内置人格支持模板：

- `recommended`：参考的品牌一致组合。
- `minimal`：嵌入设备仅保留 HTTP，Linux 仅保留 SSH 的基础组合。
- `full`：启用该品牌支持的完整服务组合，优先使用 `httpd/sshd` 等实现。

显式服务开关优先于模板。persona 作用域覆盖不会修改共享品牌表，均要求重启。常用键形式：

| 类型 | 示例 |
|---|---|
| 模板/身份 | `cam.preset`、`cam.host`、`cam.wire` |
| 服务开关与端口 | `cam.on.http`、`cam.port.http` |
| Telnet 文案 | `cam.tn.banner`、`cam.tn.login`、`cam.tn.pwprompt`、`cam.tn.prompt`、`cam.tn.retries` |
| 应用标识 | `cam.ssh.banner`、`cam.http.server`、`cam.http.realm`、`lnx.http.name` |
| 凭据 | `cam.cred.root`、`cam.cred.admin`（写入后遮罩） |
| 线行为覆盖 | `<ns>.fp.ttl`、`.mss`、`.wnd`、`.ws`、`.df`、`.ipid0` |

别名配置：

- `vdev1..7.ip`：IPv4 别名，建议放在 DHCP 地址池之外，避免与租约冲突。
- `vdev1..7.persona`：绑定已启用身份；禁用模板不能直接绑定生效。
- 别名当前要求 wire profile 使用 packet-engine 路径（如 `linux419`）；基于 lwIP 套接字的厂商 `mp_http_ui` 页面只服务主地址。
- 所有别名共享默认物理接口 MAC。品牌不同只触发叙事一致性警告，不会自动改为不同 MAC。

## 自定义身份与服务目录

自定义槽位 `u1`..`u4` 对应独立命名空间。可以先配置再设置 `uN.enable=true` 并绑定地址，整个过程重启后生效。

| 键 | 用途 |
|---|---|
| `u1.enable` | 允许启用及被虚拟地址引用 |
| `u1.id` | 配置和绑定使用的身份 id |
| `u1.brand` | 基础品牌（OUI、叙事一致性参考） |
| `u1.host` / `u1.wire` | hostname 与线行为档案 |
| `u1.net` | `wifi`、`eth`、`both` 或空（继承全局） |
| `u1.wmac` / `u1.emac` | persona 接口 MAC 默认覆盖 |

四个标准服务键为 `telnet`、`http`、`ssh`、`ftp`，对应 `.port` 端口。provider 可写 `brand` 或 `brand/behaviour`：例如 `hikvision_ipcam/telnet`、`linux_419/httpd`。空 provider 对自定义身份表示关闭该服务。provider 不提供所需行为、端口冲突、接口未编译、非法 MAC 或超出预算都会被拒绝并报告配置/启动错误。

每个身份另有 `s1`..`s4` 四个附加槽位，接受 `implementation[@version]`：

```text
set u1.http apache@2.4.38
set u1.http.port 8080
set u1.s1 apache@2.4.49
set u1.s1.port 8081
set u1.s2 openssh@7.9p1
set u1.s2.port 2222
set u1.s3 openssh@8.4p1
set u1.s3.port 2223
reboot
```

内置版本档案示例：Apache `2.4.38/2.4.49`、OpenSSH `7.9p1/8.4p1`、Dropbear `2012.55/2014.63`、vsftpd `3.0.3`。省略 `@version` 时选择参考 release；版本档案只改变共享引擎暴露的行为数据，**不代表复现该版本所有代码差异或漏洞**。

资源与兼容边界：

- 全局最多启动 24 个服务实例，另受监听和 stack419 预算约束。
- `(vaddr, port)` 冲突会拒绝，端口 `0` 依次继承 `port.<kind>` 与 release 默认端口。
- `mp_http_ui` 是单实例且主地址专用；其他服务能否重复多实例由 provider 的 `multi_instance` 能力与状态审计决定。
- 真实 SSH 实例拥有独立 wolfSSH context、协议标识与 host-key 设置，但共享 KEX 串行锁和 pre-auth 上限。
- FTP 控制监听可以重复，PASV 数据池全局共享，当前固定使用 `40021–40024`。

## 管理与日志

管理地址 `mgmt.ip` 是专用地址，不与蜜罐身份共用。`ctl.admin` 允许的管理来源为 IP 或网段；`0.0.0.0` 取消来源限制但仍要求 PSK。默认控制端口为 `55555`。HMAC 请求带 `id`、`ts`、命令参数和 `mac` 字段，时间戳在同一启动内单调。

| 分组 | 主要键 |
|---|---|
| 管理安全 | `mgmt.ip`、`ctl.port`、`ctl.psk`、`ctl.admin` |
| 会话保护 | `sess.idle_s`、`ssh.preauth_max` |
| 日志传输 | `log.unified`、`log.host`、`log.port`、`log.tcp`、`log.console` |
| 日志缓冲 | `log.queue`、`log.ring` |
| 性能与阈值 | `perf.int_ms`、`perf.heap_kb`、`perf.psram_kb`、`perf.temp_warn_c` |
| 可选链路探测 | `probe.enabled`、`probe.int_s`（默认关闭且需编译） |

`micropot_web.py` 管理的 PC 注册表保存在 `tools/devices.json`，与设备 NVS 是两层配置。注册项 PSK 可写成 `"${ENV_VAR}"`，由进程环境读取而不明文写盘。Web 配置编辑写设备 NVS，移除注册设备只改 PC 注册表，已有日志保留。
