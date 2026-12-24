# Windows 构建与运行指南

本文适用于 Windows 10/11 x64 原生环境。固件编译、烧录与 Python PC 工具不需要 Git Bash、WSL 或 MSYS2；完整 host 单元测试依赖 POSIX API，需用 WSL2 或 Docker。

## 1. 准备环境

- **ESP-IDF 6.1**：用 Espressif 安装器安装。打开 “ESP-IDF 6.1 PowerShell”，或在普通 PowerShell 中执行对应的 `export.ps1`。
- **Python 3.11+**：集成 Web 后端固定的 FastAPI 0.165.1 要求 Python `>=3.11`。若 ESP-IDF 安装器自带 Python 低于 3.11，请单独安装 Python 3.11+ 并在运行 `tools/` 服务与测试时使用它。
- **Git for Windows**：用于主仓库和子模块。
- **Node.js 22+**：仅构建/开发 `web/` 前端需要，运行后端和前端产物不需要 Node。
- **串口驱动**：原生 USB-Serial/JTAG 通常被 Windows 识别为 COM；CP210x、CH343 等桥接芯片需安装厂商驱动。

确认环境变量已加载：

```powershell
idf.py --version
python --version
node --version
```

## 2. 路径与克隆

wolfSSL 目录层级较深，部分 Windows 工具仍受传统 260 字符路径限制。建议放在 `C:\esp\micropot-c5` 之类的短 ASCII 路径，避免空格和中文目录。

```powershell
cd C:\esp
git clone --recursive https://github.com/SmallStackApple/micropot-c5.git
cd micropot-c5
git submodule update --init --recursive
```

可选开启 Git 与系统长路径：

```powershell
git config --global core.longpaths true
# 管理员 PowerShell：
New-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem `
  -Name LongPathsEnabled -Value 1 -PropertyType DWORD -Force
```

## 3. 依赖固定与编译

当前关键依赖由仓库文件锁定：

- 目标：`esp32c5`；
- ESP-IDF：6.1 分支，`dependencies.lock` 当前解析为 **6.1.1**；
- wolfSSH：托管组件 `wolfssl/wolfssh` **1.4.20**；CMake 配置时运行 `tools/patch_wolfssh.cmake`，幂等修复 `rsa-sha2-512` 字符串锚点；
- W5500：官方组件 `espressif/w5500` **2.0.0**；
- wolfSSL：自定义 fork 子模块 `third_party/wolfssl`，当前 gitlink 为 `863fcd29e6a7354daa52427bb70833f08387a81c`（包含 C5 RSA modular exponentiation 并发修复）。以 `git ls-tree HEAD third_party/wolfssl` 与 `components/wolfssl/README.md` 为核对依据。

正常编译：

```powershell
idf.py set-target esp32c5     # 首次或切换目标时
idf.py build
idf.py size
```

若删除 `managed_components/` 或切换机器，先执行 `idf.py reconfigure`。不要把 Linux 下生成的 `build/` 缓存直接用于 Windows；跨平台/跨工具链移动后删除该目录重新生成。`sdkconfig` 不提交，因为它可能包含 Wi-Fi 密码、本地 IP 与板级参数。

## 4. menuconfig、烧录与首次上线

```powershell
idf.py menuconfig
```

在 *MicroPot-C5 honeypot* 中至少配置：

- Wi-Fi SSID/密码，或 W5500 实际 GPIO 与 DHCP/静态地址；
- 默认网络接口与暴露范围（默认 Wi-Fi）；
- *Management plane* 的管理 IPv4 与非默认 `ctl.psk`；
- 主身份 persona；
- 默认统一流保持 `log.unified=true`。只有使用旧版独立采集时才设 `false` 并配置 `log.host`、`log.port`、`log.tcp`。

在设备管理器查看 COM 号后烧录：

```powershell
idf.py -p COM5 flash monitor
```

- 无法进入下载模式时：按住 **BOOT**，短按 **RESET**，松开 BOOT 后重试；先关闭其他串口监视器。
- 退出 monitor：`Ctrl+]`。
- 串口会报告主地址，例如 `honeypot online at 192.168.1.100`。Web 注册应使用**管理地址**（`mgmt.ip`），不一定是这一行主地址。
- 默认 `log.console` 关闭，事件不会逐条刷到串口；这不表示事件链路故障。

## 5. 启动 PC 服务与控制台

Windows 使用 `python`（不是 `python3`）和 `copy`：

```powershell
copy tools\devices.example.json tools\devices.json
# 先编辑 tools\devices.json 中的管理 host、端口和 PSK
python -m pip install -r tools\requirements-web.txt
npm --prefix web ci
npm --prefix web run build
python tools\micropot_web.py --no-collector
```

打开 `http://127.0.0.1:8080`。推荐注册 `"proto":"stream"`：管理和事件共用一个 TCP 端点，PSK 验证订阅，多个节点都不需要 `event_host`。组合日志写入 `logs\`，按设备拆分的日志在 `logs\devices\<name>\`。

旧版双进程模式（设备 `log.unified=false`）：

```powershell
python tools\log_collector.py --host 0.0.0.0 --port 9999 --proto both
python tools\micropot_web.py --no-collector
```

旧版 UDP/TCP 多设备日志需在注册表中设置每台的 `event_host`（真实日志源 IP）。Windows 防火墙如询问 Python 监听，只在符合你部署信任范围的专用网络配置中允许；非隔离部署应按[`OPERATIONS.md`](OPERATIONS.md#部署边界与非隔离网络)分开管理端口和蜜罐端口。

Web 远程访问与 PSK 环境变量：

```powershell
$env:MICROPOT_PSK = '设备对应PSK'
$env:MICROPOT_WEB_TOKEN = 'Web访问口令'
python tools\micropot_web.py --bind 0.0.0.0
```

绑定非回环地址不带 token 会拒绝启动。注册表里的 `"psk":"${MICROPOT_PSK}"` 会在服务进程环境中展开。不要把含真实 PSK 的 `devices.json` 或 `.env` 提交进仓库。

离线部署可将开发机构建的 `web\dist` 与源码复制到运行机，只需安装 Python requirements；Node 不是运行时依赖。使用 `--static-dir <目录>` 指定非默认前端产物路径。

## 6. 自动化测试

### Windows 原生可运行

```powershell
python -m pip install -r tools\requirements-web-dev.txt
python -m unittest discover -s test\pc -v
npm --prefix web ci
npm --prefix web test
npm --prefix web run build
```

部分 PC 测试只依赖标准库；Web 后端测试需要 dev requirements 中的 `httpx` 与 FastAPI TestClient。测试不访问真实设备。

### host 单元测试：Docker 或 WSL2

`test/host` 使用 `socketpair`、`<unistd.h>`、GNU make 和 OpenSSL，不支持原生 Windows MSVC 完整构建。避免启动 WSL 时可用 ESP-IDF Docker 镜像：

```powershell
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 make -C test/host
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 make -C test/host clean
```

WSL2 方式：

```bash
sudo apt update && sudo apt install build-essential libssl-dev make
cd /mnt/c/esp/micropot-c5
make -C test/host
```

MSYS2 可能只能链接部分测试（`test_linekit` 依赖 `socketpair`），不是完整 host 套件的受支持路径。WSL2 内挂载 Windows 目录编译若遇到权限或性能问题，可复制源码到 WSL 原生文件系统测试。

仅两个串口缓冲/编辑器目标可用 Visual Studio x64 Native Tools 环境配合 LLVM host Clang 原生编译，命令见 [`TESTING.md`](TESTING.md) 的 Host 单元测试章节。

## 7. Shell 辅助脚本

以下脚本为 POSIX shell，正常固件构建不需要它们：

- `tools/gen_host_keys.sh`：只有重新生成 host key 时需要；仓库已包含资源时不必运行。
- `tools/fingerprint_check.sh`：封装 Nmap 测试；`-O` 在 Windows 需要 Npcap 与管理员权限。
- `tools/patch_wolfssh.sh`：可选手工包装；正常 CMake 已直接执行 `patch_wolfssh.cmake`。

这些脚本可在 WSL2 或 Git Bash 中运行。Windows 跑 Nmap/爆破类工具时，只对自有和获授权的目标执行，网络无需为了蜜罐被动运行而隔离，但主动测试范围必须受控。

## 8. 常见问题

| 症状 | 原因与处理 |
|---|---|
| `wolfSSL submodule is missing` | 执行 `git submodule update --init --recursive`，确认 `third_party/wolfssl/wolfcrypt/src/random.c` 存在 |
| `wolfSSH rsa-sha2-512 patch anchor is missing` | `managed_components` 中 wolfSSH 版本或内容漂移；恢复 1.4.20 并 `idf.py reconfigure`，不要盲目放宽锚点 |
| `managed_components/...` 路径不存在 | 托管依赖未生成，运行 `idf.py reconfigure` |
| CMake 报跨平台 generator/路径错误 | 删除非本机生成的 `build/`，在已激活 IDF 的 PowerShell 重试 |
| `FileNotFoundError` / 路径过长 | 移至短路径并开启 long paths；检查 shell 工作目录 |
| `could not open port COMx` | COM 被其他 monitor 占用、端口号错误或 USB 驱动缺失 |
| 能 ping 主地址但 Web 离线 | 注册地址应为 `mgmt.ip`；核对控制端口、PSK 和 `ctl.admin` |
| 无统一事件 | 核对 `proto=stream`、`log.unified=true` 与设备 `status.log_stream`；尝试“发送测试事件” |
| 旧版事件收不到 | 检查 `log.host/port`、Windows 防火墙、网段可达与 UDP/TCP 模式一致性 |
| `stale ts` | 多客户端旧实现时间戳冲突；重试并确认使用当前 `tools/micropotctl.py` |
| 采集输出含原始 `\033[` | 终端不支持 ANSI，使用 `log_collector.py --no-color` 或 Windows Terminal |

## 9. 烧录与部署责任

编译、烧录本身可在你的开发网络完成。设备上线后是否隔离、是否对特定网段或公网开放，取决于你的授权与威胁模型。固件会模拟身份、提供登录页并记录凭据；请务必只在获授权的网络部署，并保护管理地址、Web 控制台、PSK 和采集日志。详见 [`../SECURITY.md`](../SECURITY.md)。
