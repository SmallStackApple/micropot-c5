# 扩展开发指南

扩展前请先读 [`ARCHITECTURE.md`](ARCHITECTURE.md) 的不变量。基本原则：品牌数据属于 `components/brands/`，协议引擎可复用，事件与配置保持向后兼容，新功能必须说明资源预算与验证方法。

## 新增品牌

1. 在 `components/brands/` 新建与现有 `mp_brand_hikvision`、`mp_brand_linux419` 同结构的组件目录。
2. 实现品牌元数据 `mp_brand_meta_t`：`id`、厂商/型号/固件字符串、hostname 和 `mac_oui`（首字节必须为偶数）。
3. 用协议键注册行为表 `{"proto", behavior}`，以 `{NULL, NULL}` 结束；不修改共享引擎源码来塞入品牌字符串。
4. 在可选 `init` hook 中安装文件树、伪页面或 host-key 资源，注意内存与生命周期。
5. 将组件加入 `main/CMakeLists.txt` 的 `REQUIRES`，在 `main/micropot_main.c` 的品牌注册流程中注册。
6. 如需作为可直接选择的内置 persona，在 `components/mp_core` 的 persona 定义中添加 id、`cfg_ns`、默认服务列表、hostname 与可选 wire profile。NVS 键命名空间受 ESP-IDF NVS 长度限制，`cfg_ns` 要短且唯一。
7. 增加品牌一致性、wire profile 默认和配置覆盖测试，并更新 [`PERSONAS.md`](PERSONAS.md)。

## 新增协议或行为

1. 可参考 `components/mp_ssh_banner/` 或类似纯服务组件的目录与 CMake 结构。
2. 在自己的头文件定义行为 struct，由品牌表填充；`mp_core` 和服务代码不得引用具体品牌名。
3. 通过 `mp_conn_t`（`mp_conn_recv`、`mp_conn_send` 等）处理会话，使用 `mp_linekit` 处理文本行，UDP 可复用 `mp_udp_listener`。
4. 用 `mp_evt_begin/str/int/bool/send` 发出事件。新 `evt` 名称、字段语义和单位必须写入 [`EVENTS.md`](EVENTS.md)，不能随意复用旧名表达不同含义。
5. 需要兼容旧默认绑定时，在启动装配处注册 `mp_registry_register(mp_xxx_get_ops(), mp_bind_any(PORT))`；同时通过 `mp_registry_register_release()` 提供身份无关的 release 记录。
6. 如果模块持有全局 socket、缓冲、锁或静态 session 状态，在完成审计前把 `multi_instance` 设为 false。监听器是 boot 生命周期，不能假设能无成本在线撤销并重建。
7. 加入 host 单元测试与至少一类真实客户端/异常输入验证；host stub 通过不能证明 socket 阻塞、TCP 半关闭和 PASV 等实机行为。

## 新增服务版本档案

当共享引擎足以表达差异时，为同一稳定 implementation `id` 注册新的 `version`，并指向不可变行为数据：

- 第一个注册的 release 是省略 `@version` 时的参考实现，谨慎改变注册顺序；
- `.behavior` 指向非默认 ops 行为表时，核对它的生命周期为编译期静态数据；
- 只有确认模块全部全局状态可安全重复后，才设置 `multi_instance`；
- 如果新版本差异涉及加密套件、握手状态机、解析规则或超时，需要修改协议引擎并写测试，不能只改 banner；
- 文档必须明确“行为档案”覆盖哪些字段，不声称复现上游所有实现或漏洞。见 [`CONFIGURATION.md`](CONFIGURATION.md#自定义身份与服务目录)。

## 新增 persona 或地址组合

- 内置 persona：在 `mp_core` 的 persona 表添加 id、brand、`cfg_ns`、参考服务与 `minimal_service` 规则。
- 动态自定义组合：优先复用 `u1`..`u4` 的 provider/preset 机制，而不是新增硬编码槽位。
- 虚拟地址：通过 `vdev1..7.ip/persona` 绑定，核对地址冲突、DHCP 冲突、默认接口和 wire profile packet-engine 要求。
- 新组合上线前执行 `schema` 与 `instances` 分页检查，确认最终监听器符合预期，并验证旧 `personas` 返回结构兼容。

## 新增 wire profile

在 packet engine 附近定义参数块和 `mp_wprof_t`，启动时注册，再由 persona 或 `<ns>.wire` 引用。要求：

- 与品牌应用数据解耦，不为某个厂商硬改共享默认值；
- 区分“参数预设”（TTL、窗口等）与“TCP 语义改变”（状态机、PAWS、重传逻辑等）；后者必须实现代码并写报文测试；
- 明确 per-persona 参数与 per-vdev 状态边界，避免多个虚拟 IP 共享 ISN 或 IP-ID 计数器；
- 用目标系统参考流量建立基线，并通过 `nmap` 之外的逐字段差分，不只追求一个 OS 标签。

## 新增配置键

在拥有该功能的组件中注册 `mp_cfg_key_t`：

1. 写类型/范围校验，使用 `mp_cfg_parse()` 等共享解析器，不手写不完整的 `strtoul` 转换。
2. 填写 `scope`、`group`、`description`、范围、选项、`advanced`、`dangerous` 等元数据，让 `schema` 客户端（包括 Web）正确分类显示。
3. 明确 live 或 `needs_reboot`：监听器、netif 或无法安全在线重建的状态必须标重启生效；live 键提供正确 `on_change` 与并发同步。
4. 密码、PSK、凭据标敏感并确保 list/schema、审计事件、串口历史与错误日志中遮罩。
5. 测试默认值、空字符串继承、非法输入、NVS 重启恢复、旧配置迁移和部分保存失败。

## 命名、代码与文档约定

- C 格式遵循根目录 `.clang-format`（Linux 大括号、4 空格、80 列）；提交前对改动 C 文件运行格式化检查而不是格式化无关目录。
- 组件名描述角色而不是伪装目标，例如 `mp_http_ui`、`mp_apache`、`mp_ssh_banner`。
- 公开事件名、配置键、NVS namespace 和 API 路径是稳定接口。重命名时提供兼容或迁移路径，并在 [`../CHANGELOG.md`](../CHANGELOG.md) 记录。
- 文档中的命令必须能在声明的 shell 和平台执行；新增依赖同步更新 `requirements*.txt`、`package.json`/lock 与 [`TESTING.md`](TESTING.md)。
