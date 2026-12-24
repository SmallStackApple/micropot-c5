# 测试、实机验证与结果记录

测试分为四层：**PC/前端离线自动化、POSIX host 单元测试、固件编译检查、实机集成与硬件验证**。前一层通过不能推出后一层通过，尤其是 Wi-Fi 射频、W5500、TCP/IP 指纹、flash 分区和 SRAM/PSRAM 高负载行为。

## 一、自动化测试（不需要真实蜜罐设备）

### PC 工具与 Web 后端

后端与测试依赖（FastAPI、Uvicorn、HTTPX）。Web 测试需要 **Python 3.11+**，因为锁定的 FastAPI 0.165.1 声明 `Requires-Python >=3.11`（不使用 Web 后端、只依赖标准库的独立工具不在这个下限约束内）：

```sh
python3 -m pip install -r tools/requirements-web-dev.txt
python3 -m unittest discover -s test/pc -v
python3 -m compileall -q tools
```

Windows 把 `python3` 换成 `python`。无 FastAPI 环境也可先跑标准库部分，但会缺少后端 HTTP 测试覆盖：

```sh
python -m unittest discover -s test/pc -v
```

覆盖范围包括：组合/按设备日志、来源归属与歧义拒绝猜测、性能历史顺序、注册表持久化与 `${ENV}` PSK、采集器启停、独立轮询、统一流认证与帧切分/合并、响应/事件解复用、断线重连、配置与命令校验、请求体上限、日志 byte cursor/半行、午夜文件切换、导出与 SPA 路由。

这些测试使用回环、mock 或临时目录，不证明固件真实 HMAC 串口时序、NVS 写入或射频网络行为。

### React 控制台

```sh
npm --prefix web ci
npm --prefix web test
npm --prefix web run typecheck
npm --prefix web run build
```

Vitest 覆盖注册表单跨后台刷新保留、总览设备筛选、轮询与性能回报间隔修改、配置部分保存失败保留草稿、移除确认、访问口令认证、日志筛选与完整详情。`npm test` 与 `typecheck` 应单独执行；`build` 本身也运行 `tsc -b` 并产出 `web/dist`。

#### 真实浏览器离线检查

先构建，再启动**合成数据**夹具服务器（临时目录，不读取 `tools/devices.json`）：

```sh
python3 test/pc/serve_web_review.py
# 另开终端；需 Node 22+（含全局 WebSocket）与 Chrome
node test/pc/check_web_browser.mjs http://127.0.0.1:8086
```

Chrome 不在默认路径时设置环境变量 `CHROME_PATH`。检查覆盖：

- 宽度 `1440、1024、820、768、390、320`，五条路由：总览、运行状态与图表、日志、槽位、系统设置；
- 页面文档不横向溢出（宽表格只在自己的 `.table-scroll` 内滚动）；
- 320px 首次 Tab 到 skip link、移动菜单打开/`inert` 背景/Escape 关闭、添加设备对话框；
- 390px 任务快照抽屉、320px 日志详情；
- `prefers-reduced-motion` 下页面内容保持可见，无未捕获 JS 异常与 HTTP 4xx/5xx（预期业务响应除外）。

默认截图和浏览器 profile 写入 `.taste-skill/`。不想写项目目录时设置：

```sh
MICROPOT_REVIEW_SHOTS=/tmp/micropot-shots \
MICROPOT_REVIEW_PROFILE=/tmp/micropot-profile \
node test/pc/check_web_browser.mjs http://127.0.0.1:8086
```

浏览器夹具通过不等于真实设备配置写入、轮询断线或固件高负载通过。

## 二、Host 单元测试（无硬件，但需 POSIX）

```sh
make -C test/host
```

成功末尾为 `ALL HOST TESTS PASSED`，清理：

```sh
make -C test/host clean
```

依赖：GCC、GNU make、POSIX socket、OpenSSL。Debian/Ubuntu/WSL2：

```sh
sudo apt install build-essential libssl-dev make
```

Windows 可用 Docker 避开 WSL：

```powershell
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 make -C test/host
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 make -C test/host clean
```

测试覆盖配置解析、persona preset/指纹覆盖、凭据哈希、事件构造、HTTP form 解析、Telnet 行处理/IAC、stack419 辅助函数、有界串口日志队列和串口编辑器（20/40/80 列换行、日志插入、CR/LF/CRLF、草稿恢复、超长行、提示与 plain 模式）。

两个串口测试可单独构建运行：

```sh
make -C test/host test_console_buffer test_console_editor
./test/host/test_console_buffer
./test/host/test_console_editor
```

Windows 上只针对这两个目标，可在 Visual Studio x64 Native Tools + LLVM host Clang（不是 Espressif 交叉 Clang）执行：

```bat
clang -std=c11 -Itest/host/stubs -Icomponents/mp_console_io/include test/host/test_console_buffer.c components/mp_console_io/mp_console_buffer.c -o build/test_console_buffer.exe
clang -std=c11 -Wno-deprecated-declarations -Itest/host/console_stubs/windows -Itest/host/stubs -Icomponents/mp_console_io/include test/host/test_console_editor.c components/mp_console_io/mp_console_buffer.c -o build/test_console_editor.exe
build\test_console_buffer.exe
build\test_console_editor.exe
```

## 三、固件编译与静态检查

```sh
idf.py set-target esp32c5
idf.py build
idf.py size
```

构建同时验证 wolfSSH patch anchor。修改栈、缓冲区、事件或内存策略后保存 `idf.py size` 原始输出，与提交、配置和 [`MEMORY.md`](MEMORY.md) 对照。Windows Docker 构建使用独立 build 目录避免复用 CMake cache：

```powershell
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 idf.py -B build-docker build
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 idf.py -B build-docker size
```

固件编译成功也不代表已通过实机测试。

## 四、实机验证矩阵

以下项目需在 **ESP32-C5 N16R8** 上执行。被动蜜罐功能可以部署于非隔离网络，但下列带爆破、洪泛、扫描或主动注入步骤的测试只能针对你拥有或明确授权的测试对象与网络执行。

### A. 基础网络、配置与串口恢复

| 场景 | 最小步骤 | 通过判据 |
|---|---|---|
| 首次启动与 NVS | 烧录、设置网络/管理 PSK/身份、重启两次 | 地址与管理稳定，配置不意外丢失，默认 PSK 警告在修改后消失 |
| 串口编辑 | 20/40/80 列换行、日志插入、Tab/历史、长粘贴、Ctrl-L | 输入不被吞/错行，超长输入不执行截断命令，`plain` 无 ANSI 重绘 |
| 串口秘密保护 | 输入含 `set` 密码/PSK 的历史与列表 | 历史不保存秘密命令，schema/list 与错误中秘密遮罩 |
| 本地恢复 | 改错 Wi-Fi/管理 IP 后用串口恢复 | 可查看覆盖与 `[reboot]` 标记，恢复后旧 PSK 不再可用 |

### B. Wi-Fi、W5500 与双接口

至少构建并实跑 Wi-Fi-only、W5500-only、Wi-Fi+W5500 三种配置，记录实际板卡 GPIO 与接线：

1. 各自 DHCP 和静态 IPv4，插拔/断开网络后链路恢复、重新获取租约或恢复静态绑定。
2. 经 W5500 执行 ping、Telnet、HTTP、FTP（含 PASV 下载）、SSH 与日志发送。
3. ARP 与 `ifconfig` 的 MAC 一致；接口 MAC 与全局 override 优先级符合文档。
4. `net.scope=default`：选哪个默认接口，主身份就只暴露在其上；另一接口即使获得 IP 也不提供主 persona 服务。
5. `net.scope=both`：两个物理 IP 的相同协议探针使用各自 ingress 接口和源 MAC 回复；虚拟别名和管理别名只在默认接口。
6. 重复静态 IP/MAC、启用未编译接口、`both` 但一个接口禁用等配置给出明确拒绝或启动错误，不静默双地址冲突。
7. 记录 RSSI/链路恢复与连接日志，核对 secondary `net.up` 与 `if` 字段。

### C. 统一管理与事件流

1. `log.unified=true` 注册 `proto=stream` 并加 `--no-collector`：管理可读，`status.log_unified=1`、`status.log_stream=1`，无 9999 旧监听也不影响统一归档。
2. 分页读取 `schema` 与状态轮询时发送 `log.test`：响应按请求 ID 对应，不进入 JSONL；测试事件只写入正确组合和设备文件。
3. 停止 Web 后产生事件，再重启 Web：新订阅 `log.stream` 正常出现，离线事件以 `replay:true` 回放，顺序和重复策略符合预期。
4. 错 PSK 订阅被拒且不写事件；两台设备事件按各自连接归属，不受 `event_host` 或事件 `sip` 干扰。
5. `log.unified=false` 时订阅明确失败；切回 UDP/TCP 旧管理与采集，验证后再恢复统一配置。
6. 多管理客户端并发、慢读客户端和断线重连下无响应串包、管理响应写入事件日志或重复订阅失控。

### D. 槽位、版本档案与自定义 persona

1. 用已有 `persona`、`vdevN.*` 和旧 provider 覆盖的配置升级：不加 `sN` 时监听集合与行为不变。
2. 同一编辑周期禁用自定义身份、改端口/绑定等：重复别名、管理地址冲突、空身份、禁用 persona 绑定在保存/重启时被明确拒绝。
3. 同 persona 两个 Apache 不同端口/版本，两个 OpenSSH 不同版本，以及多个 FTP/SSH 组合：各实例页面、`Server`、协议标识与 host-key 配置符合对应 release，不串用首个实例全局数据。
4. `services`、`instances` 分页完整，重复协议类型与非空槽都出现；旧客户端 `personas` 字段形状保持兼容。
5. 测试 24 实例上限、stack419 listener 预算、`(vaddr, port)` 冲突、`mp_http_ui` 单实例限制和 PASV 池。
6. `u1` 跨品牌组合 `hikvision` Telnet + Apache/OpenSSH/vsftpd：协议 greeting/header/算法与 provider 相符而非基础 brand；`uN.net` 的 `wifi/eth/both` 不意外把蜜罐服务放到未选接口。
7. `recommended/minimal/full`、`.fp.*` 与凭据覆盖分别核对实际开放端口、配置 schema 与文档；修改阈值后恢复。

### E. 报文指纹与真实客户端

以下示例在命令可用且有权限的环境执行，仅针对获授权目标：

```sh
ip=<设备IP>
nmap -O --osscan-guess "$ip"
nmap -sV -p21,22,23,80 "$ip"
nmap --script ssh2-enum-algos -p22 "$ip"
ssh root@"$ip"
hydra -l root -P wordlist.txt "ssh://$ip"
lftp -u root,toor "$ip" -e "ls /etc; get /etc/passwd; bye"
curl -i "http://$ip/nonexistent"
```

`tools/fingerprint_check.sh` 封装部分 Nmap 命令。`linux-419` 预期出现 Linux 4.19 定向 guess 与 Apache/OpenSSH/vsftpd 参考身份，但不同 Nmap 数据库、网络时延和权限可能改变判定；必须记录 Nmap 版本与完整输出。

per-persona wire 验证：

1. 无覆盖时先采集基线，与先前 golden 对比。
2. 两个别名绑定不同 persona 或 `<ns>.fp.*`，重启后分别发 SYN、closed RST、ICMP、UDP 探针，确认 TTL、DF、MSS、窗口和 options 各按目标 profile。
3. 同时建立重传会话和 FTP PASV：已建立会话不因为其他 alias 连接而切换 profile；检查 FTP 数据通道。
4. 比较各 alias 的 ISN 与 ICMP IP-ID 序列，无意外共享简单计数器（共享物理 MAC 是预期）。
5. `vendor mp_http_ui` 响应单独报告为 lwIP，不与 stack419 结果混为一组。

### F. Golden 事件流回归

固件行为修改需要新旧版本等价交互对比。基线与候选环境应保持网络、persona、端口与客户端参数一致：

```sh
python3 tools/log_collector.py --out logs/baseline &   # 旧固件
python3 tools/mock_client.py --host <ip> --persona camera --mode all
# 停止基线 collector，切到候选固件与独立目录后重复
python3 tools/log_collector.py --out logs/candidate &
python3 tools/mock_client.py --host <ip> --persona camera --mode all
python3 tools/golden_check.py logs/baseline/micropot-*.jsonl \
                            logs/candidate/micropot-*.jsonl --ignore sid
```

Shell 的后台 `&` 写法适合 Linux/WSL；其他终端可手动分别运行。差异需要逐条解释是预期功能变化还是回归。

### G. 负载、资源与告警

在并发连接、SSH pre-auth 压力、连接 churn、慢 FTP/HTTP 会话与日志目标不可用/恢复组合下持续运行并记录：

- `svc.overload`、`log.dropped`、`session.reaped`；
- `system.perf` / `status` 的 `heap_min`、`heap_largest`、`psram_min`、`wolf_peak`、TCB 水位、SYN drop/retransmit 和 CPU%；
- `micropotctl.py ... tasks` 的任务栈水位与 runtime；任务 `runtime_us` 32 位回绕（约 71.6 分钟）不能误判 CPU 异常；
- 是否有 TWDT 复位、panic、PSRAM-task NVS 访问异常或采集器失联导致业务停顿；
- 发送端、接收端、组合文件和设备文件的事件数量/序号连续性。

告警阈值验证：临时设 `perf.int_ms=5000`，调高 `perf.heap_kb`/`perf.psram_kb` 或降低 `perf.temp_warn_c` 使阈值可触发，检查一次边沿与恢复语义；将 TCB 推至 `stack.tcbs` 的 15/16 验证 `tcb_near_cap`。**测试后恢复原阈值和 `perf.int_ms`。**

长稳测试应超过小时级并覆盖至少一次计划重启或断电恢复（在备份 NVS/配置后），记录每天日志量、ring 占用和文件轮换。测试时不要打开 `log.console` 或周期 link probe，以免改变负载条件。

## 五、结果记录模板

每次报告验证时复制并填写，未执行项写“未执行”而不是删除：

```text
Git 提交：
固件版本 / idf.py --version：
构建目标与 sdkconfig 摘要（网络、persona、stack/会话预算）：
依赖状态：git submodule status；wolfSSH/W5500 版本
板型、接口、接线与供电：
网络拓扑与测试授权范围（不发布敏感拓扑/密钥）：
测试命令、客户端/工具版本与起止时间：
自动化结果：
实机通过项：
实机失败/退化项与原始日志位置：
内存/资源关键峰值（附单位）：
未验证范围与原因：
```

## 六、文档与纯 Web 改动的最低检查

文档改动运行：

- 相对 Markdown 链接与锚点核对；
- 文档命令与当前 CLI `--help`、源码参数核对；
- `python3 tools/check_docs.py`（本地离线验证项目文档链接与标题锚点）；
- `git diff --check`。

纯 Web 改动至少运行 `test`、`typecheck`、`build` 与浏览器夹具检查；不把固件测试结果写成已重跑。文档引用仓库历史测量值时必须标明是历史参考，不伪装为当前提交实测。
