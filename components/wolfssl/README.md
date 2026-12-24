# wolfSSL ESP-IDF 适配层

本目录把根仓库固定的 `third_party/wolfssl` 子模块适配到 MicroPot-C5 构建，不包含第二份 wolfSSL 源码副本。

当前 gitlink 固定提交：`863fcd29e6a7354daa52427bb70833f08387a81c`（自定义 fork，包含 C5 RSA modular exponentiation 并发修复）。仓库 gitlink 是最终依据，可用以下命令核对：

```sh
git ls-tree HEAD third_party/wolfssl
git submodule status third_party/wolfssl
```

## 适配内容

- `CMakeLists.txt` 包含上游 ESP-IDF adapter，并优先使用项目维护的 `include/user_settings.h`；确保所有引用 wolfSSL 头的目标都看到 `WOLFSSL_USER_SETTINGS`。
- `Kconfig` 来自对应上游模板，默认 `CUSTOM_SETTING_WOLFSSL_ROOT` 改为空字符串，由本组件显式传入子模块路径。
- `include/config.h` 是上游 dummy header。
- `include/user_settings.h` 以上游模板为基础，包含项目所需的 wolfSSH、多线程与 ESP32-C5 配置。
- ESP-IDF 6.1 以 gnu23 编译 C，而上游 `esp_sdk_mem_lib.c` 使用 `thread_local` 作为标识符；本适配层仅对该文件指定 `-std=gnu17`。

## 与上游模板的关键差异

更新上游前请逐项对照源码，而不是只看本列表：

1. `FP_MAX_BITS` 配置支持 FFDHE-4096 等 group 所需的大数位数。
2. RSA 与 ECC 同时启用，支持 RSA/ECDSA SSH host keys 和相应算法；RSASSA-PSS 等由 wolfSSH/项目配置共同约束。
3. 不禁用 FreeRTOS 多线程：模板中的 `SINGLE_THREADED` 必须保持注释关闭，项目允许多个 SSH 任务并发。
4. ESP32-C5 RSA 硬件加速配置：`ESP_RSA_EXPT_YBITS` 设为 `32` 以优化小 public exponent，不启用旧的 `NO_WOLFSSL_ESP32_CRYPT_RSA_PRI_EXPTMOD` 一刀切禁用；C5 `X == Z`（别名参数）modular exponentiation 与硬件并发问题由固定子模块提交中的 `esp32_mp.c` 改动处理。
5. wolfSSH 相关的内存、KEX/算法与 `WOLFSSH_NO_*` 配置需要与 `components/mp_ssh_server` 和 `dependencies.lock` 保持一致。wolfSSH 本身仍是托管组件 1.4.20，不在这个子模块目录中。

## 更新 wolfSSL 子模块

1. 在 `third_party/wolfssl` 中确认或检出目标 fork 提交，回到根目录确认 `git add third_party/wolfssl` 将更新 gitlink。
2. 对照新提交上游 ESP-IDF 模板的 `CMakeLists.txt`、`Kconfig`、`include/config.h` 和 `include/user_settings.h`，重新评审上述项目差异与 `SINGLE_THREADED`/C5 RSA 设置。
3. 同步更新本 README 与 [`../../docs/BUILD-WINDOWS.md`](../../docs/BUILD-WINDOWS.md) 中的固定提交 hash。
4. 删除或隔离旧 CMake 缓存后 clean build，执行 `idf.py size` 并更新内存基线说明。
5. 在 ESP32-C5 上运行单连接 SSH、并发 SSH KEX 与 pre-auth 压力测试，确认 RSA modexp 结果、并发锁和内存水位稳定；仅编译成功不够。
