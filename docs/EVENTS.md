# 事件与日志参考

设备将事件编码为 **每行一个 JSON 对象（JSONL）**。默认统一通道使用一条经过 HMAC 鉴权的 TCP 连接同时传输管理响应与事件；旧版模式使用独立 UDP/TCP 日志传输。字段结构在两种模式下保持一致。

## 基本结构

```json
{"v":1,"ts":123456,"boot":7,"seq":1042,"sid":33,"evt":"telnet.login_attempt",
 "proto":"telnet","persona":"ipcam-01",
 "sip":"192.168.1.66","sport":51023,"dip":"192.168.1.100","dport":23,
 "data":{"user":"admin","pass":"12345","result":"fail","attempt":1}}
```

| 字段 | 含义 |
|---|---|
| `v` | 事件 schema 版本，当前为 `1` |
| `ts` | 设备启动后的毫秒数；部分 PC 侧记录或导出场景需结合 boot 判断 |
| `boot` | NVS 维护的启动计数，用于区分一次与另一次启动 |
| `seq` | 启动内事件序号 |
| `sid` | 会话标识，用于关联同一连接的事件 |
| `evt` | 事件名。历史接口中多数协议事件已带完整前缀（如 `telnet.connect`），部分系统事件使用短名（如 `perf`、`alert`） |
| `proto` | 来源协议或子系统，如 `telnet`、`http`、`ssh`、`ftp`、`net`、`system` |
| `persona` | 产生事件的虚拟身份 |
| `sip` / `sport` | 来源地址与端口 |
| `dip` / `dport` | 目标地址与端口 |
| `data` | 事件特定负载；不同事件只提供相关字段 |

## 常见事件

| 类别 | 事件示例 | 典型用途 |
|---|---|---|
| 网络与服务 | `net.up`、`svc` | 网络上线、监听服务启动 |
| Telnet | `telnet.connect`、`telnet.login_attempt`、`telnet.command`、`telnet.disconnect`、`telnet.download` | 连接、登录尝试、命令、下载 URL 与退出原因 |
| HTTP | `http.request`、`http.login_attempt`、`http.notfound` | 请求路径、凭据和未命中资源 |
| SSH | `ssh.connect`、`ssh.banner`、`ssh.auth_attempt`、`ssh.command`、`ssh.disconnect` | 客户端 banner、认证和会话命令 |
| FTP | `ftp.login_attempt`、`ftp.download` | 登录与文件下载行为 |
| 过载与资源 | `svc.overload`、`session.reaped`、`log.dropped` | 会话预算耗尽、空闲连接回收与日志丢弃 |
| 配置 | 标签 `system.config`、`system.config_warn`（原始 `evt` 分别为 `config`、`config_warn`） | 配置审计与风险警告 |
| 性能与告警 | 标签 `system.perf`、`system.alert`（原始 `evt` 分别为 `perf`、`alert`） | 周期指标和阈值越界 |
| 日志链路 | `evt="log.stream"`、`evt="log.test"`（均为 `proto="system"`） | 订阅状态与端到端链路测试 |

控制台显示事件标签时做防重复拼接：`evt` 已包含 `.`（或已是 `${proto}.*`）则直接显示 `evt`，否则显示 `${proto}.${evt}`。因此 `evt="telnet.connect"` 显示为 `telnet.connect`，`evt="perf"` 显示为 `system.perf`。原始 JSON 字段不做重写，以保持既有 schema 兼容。

`telnet.disconnect.reason` 可取值：`logout`、`reboot`、`timeout`、`closed`、`auth_failed`、`send_error`。`ssh.banner.client` 保存客户端版本串。

## 性能事件与计数语义

性能事件（日志标签 `system.perf`，原始字段为 `proto="system"`、`evt="perf"`）的间隔由 `perf.int_ms` 控制：默认 60000 ms，`0` 关闭，非零最小 500 ms、最大 3600000 ms。小于旧版 `perf.int_s` 的遗留配置会迁移一次。修改该键立即生效，不需重启。串口 `status` 与控制协议的 `status` 使用同一个 `mp_perf_snapshot()` 采样器，不依赖采集器在线。

| 分组 | 字段 |
|---|---|
| 内部/PSRAM | `heap_free`、`heap_min`、`heap_largest`、`psram_free`、`psram_min` |
| 会话与 TCB | `sessions`、`sessions_accepted`、`session_overloads`、`tcbs`、`tcb_cap`、`tcb_estab`、`tcb_syn_recv`、`tcb_time_wait` |
| stack419 流量 | `syn_rx`、`syn_dropped`、`s419_accepts`、`retransmits`、`rst_sent`、`s419_rx_bytes`、`s419_tx_bytes`、`s419_tx_errors` |
| wolfSSL / lwIP | `wolf_cur`、`wolf_peak`、`wolf_allocs`、`lwip_tcp_pcb`、`lwip_pbuf` 及对应 `*_max` 水位 |
| 日志健康 | `log_dropped`、`log_queued`、`log_send_failed`、`log_reconnects` |
| 系统与射频 | `uptime_s`、`task_count`、`reset_reason`、`cpu_mhz`、`cpu_pct_x10`、`rssi`、`temp_c_x10`、`rx_age_ms`、`tick_delta` |

计算速率前请区分字段口径：

- 会话、SYN、重传、字节、错误和 wolfSSL 分配等计数器自启动以来累计，应取相邻样本差值。
- `cpu_pct_x10` 为上一个采样区间的全系统忙百分比乘 10，两个样本后才有效。
- `log_dropped` 保留日志器待报告丢弃语义，不是简单的实时队列长度。
- `temp_c_x10 = -1270` 表示温度不可用，`rx_age_ms = -1` 表示尚未收到入站包。
- `heap_largest` 反映最大连续内存块，比总可用内存更能提示碎片化。

## 阈值告警

阈值告警（日志标签 `system.alert`，原始字段为 `proto="system"`、`evt="alert"`）使用 `kind` 与 `value`。阈值键为 `perf.heap_kb`、`perf.psram_kb`、`perf.temp_warn_c`（温度阈值 `0` 为关闭）：

| `kind` | 含义与恢复语义 |
|---|---|
| `heap_min` | 内部内存最低水位越限；本启动内锁存 |
| `psram_min` | PSRAM 最低水位越限；本启动内锁存 |
| `temp_high` | 温度超过阈值；恢复正常后重新武装 |
| `tcb_near_cap` | TCB 达到配置上限的 15/16；恢复正常后重新武装 |
| `tcpip_tick_stalled` | 连续两个周期心跳无进展；恢复后重新武装 |
| `log_dropped` | 检测到日志丢弃 |

降低锁存阈值会再次允许相应触发。测试阈值后应恢复原配置。Web 告警抽屉当前由上下线、日志丢弃等运行状态变化驱动，原始告警 JSON（`proto="system"`、`evt="alert"`）完整内容以 JSONL 日志为准。

## 管理流、回放与归属

默认 `log.unified=true` 时：

1. PC 对设备 `host:port` 建立持久 TCP，并发送带正常签名的 `cmd=stream`。
2. 收到 `{"ok":true,"result":"ready",...}` 后，响应按请求 `id` 配对，事件按 `evt` 分流。
3. 无订阅者或发送失败的事件进入 SPIFFS 离线 ring。新订阅发出 `proto="system"`、`evt="log.stream"` 的事件并优先回放离线数据；回放帧带 `replay:true`。
4. 每台设备只允许一个事件订阅者。其他已签名管理请求仍可使用 UDP 或 TCP；UDP 不支持订阅事件。
5. PC 直接以注册表的认证设备身份写入设备日志，因此同地址多设备或事件内 `sip` 都不会造成归属混淆。`event_host` 不用于统一通道。

## 日志文件与旧版兼容

- 组合日志：`logs/micropot-YYYYMMDD.jsonl`（目录可由 `--log-dir` 修改）。
- 按注册设备拆分：`logs/devices/<device-name>/`；统一通道和内置兼容采集器都会写入。
- Web 日志页按字节游标增量读取，只在完整行上推进 offset；跨午夜换文件时重新读取新文件前缀。浏览器内存最多保留最近 2,000 条已加载记录，导出的 JSONL/CSV 覆盖所选文件全部内容。
- `--no-collector` 只关闭旧版 UDP/TCP 监听，不关闭统一流的接收、回放或 JSONL 写入。

`log.unified=false` 时使用 `log.host`、`log.port`、`log.tcp` 和旧版 UDP/TCP 采集。多台旧版设备需要在注册项中把 `event_host` 设为各设备真实日志源 IP；多设备收到无法明确归属的旧版事件时会增加 `unmatched` 而不是猜测设备。UDP 是尽力投递，不能发现静默离线采集器；需要确认送达时使用 TCP 并检查重连和离线 ring 指标。

串口 `log.console` 只是本地事件回显，与采集链路独立。开启后事件回显和诊断日志共享本地有界队列，终端队列满时只影响本地显示，不改变采集器投递。
