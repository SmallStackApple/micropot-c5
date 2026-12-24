# 内存预算与分配策略

ESP32-C5 N16R8 有 **320 KB HP SRAM、8 MB PSRAM 与 16 MB flash**。HP SRAM 最紧缺：任务栈、FreeRTOS 对象、lwIP 缓冲与部分 wolfSSL 工作集共同竞争。PSRAM 容量大但较慢，且 flash cache 关闭期间（NVS commit、flash/OTA 操作）不得访问依赖 PSRAM 栈的执行上下文。

测量静态尺寸的标准命令：

```sh
idf.py size
```

不要在本文件中写入个人机器激活脚本。复现实测时还应记录 `git rev-parse HEAD`、`idf.py --version`、目标、menuconfig/sdkconfig 摘要和分区表；不同配置的静态数字不可直接横向比较。

## Flash 分区表

以根目录 [`partitions.csv`](../partitions.csv) 为准：

| 分区 | 类型 | 偏移 | 大小 | 当前用途 |
|---|---|---:|---:|---|
| `nvs` | data/nvs | `0x9000` | 24 KB | 配置覆盖、启动计数等 |
| `phy_init` | data/phy | `0xf000` | 4 KB | PHY 校准数据 |
| `factory` | app | `0x10000` | 3 MB | 固件应用镜像 |
| `storage` | data/spiffs | `0x310000` | 4 MB | 当前用于日志离线 ring 相关 SPIFFS 能力；可写人格文件系统仍需另行实现与规划 |

`storage` 当前承担 SPIFFS 离线 ring 存储。可写人格文件 overlay 是后续路线项，不能简单地“另找空闲分区”假设不与它共享：启用前必须明确同一分区的配额、格式、写寿命与离线日志保留边界。

## 静态尺寸记录

旧文档曾记录 phase-1 参考值（约 1.34 MB flash sections、164 KB HP SRAM），这些数字**不代表当前固件**。另一次本地 ESP-IDF 6.1.1 构建记录为：

| 区域 | 那次历史记录 | 说明 |
|---|---:|---|
| HP SRAM | 172,749 B / 320,928 B（剩余 148,179 B） | 含当时自定义身份/provider 元数据、配置放 PSRAM、性能事件和运行统计 |
| LP SRAM | 24 B / 16,384 B | 历史构建值 |
| Flash sections | 1,435,792 B | `idf.py size` 当时报告口径 |
| 应用二进制 | `0x17d1f0` | 对比 3 MiB 分区时约 50% |

由于这段记录未绑定提交哈希和完整 `sdkconfig` 指纹，本文件将其保留为**历史参考而非当前基线**。改动内存结构后，以当前提交实测替换本节，并附上元数据与 `idf.py size` 原始输出摘要。

## 动态分配与位置

下表描述默认/常见分配策略，精确值受 `sdkconfig` 和运行负载影响：

| 消费者 | 规模/估算 | 位置 | 约束 |
|---|---|---|---|
| 运行时配置槽 | 640 × 约 156 B，约 98 KB，一次性 | PSRAM | PSRAM 分配失败回退内部 RAM，必须检查启动日志与 heap 余量 |
| lwIP 连接任务栈 | 约 5 KB × 会话 | PSRAM | `xTaskCreateWithCaps`；退出由 reaper 回收 |
| stack419 连接任务栈 | 约 16 KB × 会话 | PSRAM | 含 wolfSSL RSA 硬件 modexp 栈帧需求 |
| 配置 NVS worker 栈 | 4 KB | HP SRAM | 所有 NVS load/save/erase 集中执行，避免 PSRAM 栈任务在 cache off 时运行 |
| accept-loop 栈 | 4 KB × listener | PSRAM | lwIP backend |
| UDP listener 栈 | 4 KB × listener | PSRAM | 监听器基础设施；不表示所有 UDP 应用服务已完成 |
| 事件队列 | 24 项，约 33 KB | PSRAM | 有界队列、满时丢弃；数据缓冲容量为完整性能快照留出空间 |
| 性能任务栈 | 5 KB | HP SRAM | 快照与嵌套告警事件 |
| 主启动任务栈 | 8 KB | HP SRAM | `app_main` 返回后释放 |
| 串口任务栈 | 5 KB | HP SRAM | 本地 CLI/事件回显 |
| stack419 RX/TX ring | 4 KB + 16 KB / TCB（默认口径） | 优先 PSRAM | 会话关闭过程提前释放，见下文 |
| wolfSSH KEX/channel | 每次 KEX 数十 KiB 量级 | ≥2 KB 优先 PSRAM | `mp_wolfmem` 分配器，小块仍走内部内存 |
| logger 任务栈 | 8 KB | HP SRAM | 需执行 NVS/SPIFFS 等操作 |
| logger 行/ring 缓冲 | 约 5.8 KB 固定 `.bss` | HP SRAM | 单 logger 任务访问，避免 `FILE` 惰性锁分配 |

## 三类主要运行预算

| 池 | 内容 | 成本模型 | 观察字段 |
|---|---|---|---|
| stack419 TCB（PSRAM 为主） | 蜜罐与管理连接 | 默认 RX 4 KB + TX 16 KB ≈ 20 KiB/TCB，关闭后提前释放 ring | `tcbs`、`tcb_cap`、`tcb_estab`、`tcb_syn_recv`、`tcb_time_wait`、`psram_free`、`psram_min` |
| wolfSSL/wolfSSH | KEX 工作集与通道缓冲 | 每个在途 KEX 数十 KiB，`ssh.preauth_max` 限制并发 | `wolf_cur`、`wolf_peak`、`wolf_allocs` |
| HP SRAM | lwIP、任务栈、小对象与队列元数据 | 固定占用 + 每会话内部状态 | `heap_free`、`heap_min`、`heap_largest`、`lwip_tcp_pcb`、`lwip_pbuf` 及 `*_max` |

默认 `stack.tcbs` 常见值为 96、RX+TX 合计约 20 KiB，理论 ring 上限约 1.9 MiB，但这不是 PSRAM 总预算承诺：连接任务栈、队列、SSH 和 lwIP 同时消耗内存。计算时以当前 `stack.rx_cap`、`stack.tx_cap`、`stack.tcbs` 和实际 `status` 为准。

## 不能随意破坏的分配约束

- **PSRAM 栈任务不直接做 flash/NVS 操作。** flash 操作关闭 cache 时不能执行 PSRAM 指令或栈。配置持久化统一交给 HP SRAM NVS worker，logger 任务也在 HP SRAM 栈上运行。
- **连接退出由 `mp_reap` worker 删除。** 不使用 `vTaskDeleteWithCaps(NULL)` 自行清理；那会临时创建 HP SRAM cleanup 任务，在内存压力下可能无法分配并触发 `abort()`。
- **logger 使用 VFS fd 而非 stdio `FILE`。** `fopen` 的 picolibc 锁会惰性分配，低内存时可能直接失败退出。
- **wolfSSL/wolfSSH 分配器 PSRAM 感知。** `mp_wolfmem.c` 对 ≥2 KB 请求优先 PSRAM，失败可回退内部内存；小块保持内部。修改 wolfSSL 配置后必须确认 `XMALLOC_USER` 仍生效。
- **内部 RAM 保留阈值。** `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=32768` 防止 PSRAM 分配抢走 Wi-Fi/lwIP 所需内部池；修改保留值要配合射频与并发测试。
- **TCB ring 提前释放。** RX ring 在应用 detach 后释放，TX ring 在全部字节 ACK 后释放，避免连接 churn 把整个 TIME_WAIT/FIN_WAIT_2 的 ring 钉住。TCB 表本身仍受硬上限保护，满时拒绝/丢弃新 SYN。
- **会话上限是全局预算。** `CONFIG_MICROPOT_MAX_SESSIONS` 跨 lwIP 与 `s419` 共享，超限连接快速接受后关闭并发 `svc.overload`。多 listener、多 persona 不会自动获得各自独立配额。

## 何时重测与如何判定通过

以下变化后必须重新 `idf.py build`、`idf.py size`，并跑实机水位测试：

- 任务栈、ring、事件结构、配置槽数、host key 或 wolfSSL 缓冲变化；
- 会话、TCB、pre-auth、PASV 或监听器预算变化；
- `storage` 分区、SPIFFS、NVS 或 flash layout 变化；
- ESP-IDF、wolfSSL 或 wolfSSH 版本/patch 锚点变化。

测试至少覆盖：启动后基线、正常多协议会话、持续 connection churn、SSH pre-auth 并发、日志目标不可达与恢复。同时记录 `heap_min`、`heap_largest`、`psram_min`、`wolf_peak`、`tcbs`、队列/丢弃计数与是否发生看门狗复位。只看总 free heap 正常就判定安全是不够的。
