# 参与开发

感谢为 MicroPot-C5 提交问题或代码。本文件说明当前仓库的开发与验证约定。

## 提交问题

- 先确认问题能在当前 `main` 上复现，并注明提交哈希。
- 写明 ESP32-C5 板型、网络接口（Wi-Fi / W5500）、ESP-IDF 版本、关键配置与连接方式。
- 固件问题附最小复现步骤和脱敏后的串口/事件记录；Web 问题附浏览器版本、页面与 API 响应。
- 不要上传真实口令、PSK、私钥、第三方个人数据或可识别的攻击者个人信息。
- 安全漏洞请按 [`SECURITY.md`](SECURITY.md) 处理，不要直接公开 PoC 或有效密钥。

## 开发环境

- 固件：ESP-IDF **6.1**（当前锁定测量版本为 6.1.1），目标 `esp32c5`。
- PC 工具与 Web 后端：Python **3.11+**（FastAPI 0.165.1 要求 `>=3.11`）；依赖见 `tools/requirements-web*.txt`。
- 前端：Node.js **22+** 与 npm，工作目录为 `web/`。
- 初始化子模块：

```sh
git clone --recursive https://github.com/SmallStackApple/micropot-c5.git
cd micropot-c5
```

已经克隆但未包含子模块时，执行 `git submodule update --init --recursive`。

## 修改原则

- 品牌相关数据放在 `components/brands/`，通用协议引擎不得依赖具体厂商。
- 网络服务优先使用 `mp_xport`；事件通过 `mp_log` 产生，不在服务中硬编码采集端。
- 事件 `proto`、`evt` 字段和公开管理 API 属于兼容接口。修改格式时必须同时更新文档和回归测试。
- 配置键需要严格校验、NVS 持久化及重启语义，并填充 `mp_cfg` 的范围、分组、描述和危险等级元数据。
- 不用固定常量掩盖资源问题。修改任务栈、缓冲区、会话或 TCB 上限后，检查 SRAM、PSRAM 和分区预算。
- 用户可见文案使用简洁中文；命令、配置键、协议名和代码标识保持原文。
- C 代码遵循根目录 `.clang-format`，前端遵循现有 TypeScript/React 组件与样式组织方式。

## 根据改动范围运行测试

### PC 工具与后端

```sh
python -m pip install -r tools/requirements-web-dev.txt
python -m unittest discover -s test/pc -v
python -m compileall -q tools
```

### 固件 host 单元测试

```sh
make -C test/host
```

完整 host 测试依赖 POSIX socket 与 OpenSSL；Windows 上请使用 WSL2 或 ESP-IDF Docker 镜像。命令与备选方案见 [`docs/TESTING.md`](docs/TESTING.md)。

### Web 控制台

```sh
npm --prefix web ci
npm --prefix web test
npm --prefix web run typecheck
npm --prefix web run build
```

UI 布局或交互变更还应使用 `test/pc/serve_web_review.py` 和 `test/pc/check_web_browser.mjs` 检查桌面与移动端，不要连接真实设备做自动界面测试。

### 固件与实机

修改 C 固件、Kconfig、分区、协议或资源策略时，至少执行：

```sh
idf.py set-target esp32c5
idf.py build
idf.py size
```

host 或离线后端测试通过不代表射频、报文指纹、Wi-Fi/W5500、flash 分区或高负载实机行为已经验证。请在 PR 描述中区分：

- **已自动验证**：列实际运行的命令。
- **已实机验证**：列板型、配置、工具和结果。
- **未验证**：明确写出原因，不用推测补全。

## 提交与 PR

- 一个 PR 聚焦一个目标，避免混入格式化全仓库或无关资源。
- CI（`.github/workflows/ci.yml`）会在 PR 上运行 PC、host、Web、Chromium、文档与 ESP-IDF 构建检查。在本地能运行的对应检查应先通过；不能运行的实机项按上文要求如实说明。
- PR 描述包括问题、方案、兼容性影响、验证结果和已知限制。
- 新增用户可见功能时同步更新 README、专项文档与变更记录。
- 提交 PR 即表示你有权公开这些贡献，并同意将其按仓库根目录 [`LICENSE`](LICENSE) 提供。
