# Memory budget & policy

The ESP32-C5 (N16R8) has **320 KB HP SRAM**, **8 MB PSRAM** and **16 MB
flash**. HP SRAM is the scarce resource: every task stack, the FreeRTOS
objects, lwIP buffers and wolfSSH working memory compete for it. PSRAM is
plentiful but slower, and its stacks must not be touched while the flash
cache is disabled (NVS commit, OTA).

Measure with:

```sh
source /home/xiaoboluo/.espressif/tools/activate_idf_v6.1.sh
idf.py size
```

## Partition table (`partitions.csv`)

| Name | Type | Offset | Size | Use |
|------|------|--------|------|-----|
| `nvs` | data/nvs | 0x9000 | 24 KB | boot counter, config |
| `phy_init` | data/phy | 0xf000 | 4 KB | PHY calibration |
| `factory` | app | 0x10000 | 3 MB | application image |
| `storage` | data/spiffs | 0x310000 | 4 MB | reserved for the planned writable overlay |

## Static usage (historical baseline)

These figures are a phase-1 reference, not a current firmware measurement.
Run `idf.py size` after dependency or memory-layout changes and update the
table deliberately rather than treating it as a live budget. The expanded
`MP_CFG_MAX_KEYS = 640` is allocated once from PSRAM by the ESP backend; host
tests fall back to `calloc`. Four custom persona profiles each expose
service-provider, identity, network and fingerprint metadata even while the
slot is disabled, so the larger table is intentional. If PSRAM allocation
fails the backend falls back to internal SRAM, reducing heap headroom; check
boot logs and `status` after changing profile limits. Per-vdev fingerprint
contexts add only parameters, ISN state and counters; TCB/ring budgets remain
global.

| Region | Used | Total | Free |
|--------|------|-------|------|
| Flash (`.text`+`.rodata`+…) | ~1.34 MB | 3 MB app | 51% |
| HP SRAM (`.text`+`.data`+`.bss`) | ~164 KB | 320 KB | ~150 KB |
| LP SRAM | 24 B | 16 KB | — |
| PSRAM | config table + s419 session rings | 8 MB | ~all |

Current host ESP-IDF 6.1.1 build with custom persona/provider metadata,
PSRAM-backed configuration, expanded performance events and FreeRTOS
run-time statistics (`build`, ESP32-C5, local sdkconfig):

| Measurement | Used | Remaining |
|---|---:|---:|
| HP SRAM | 172,749 B / 320,928 B | 148,179 B |
| LP SRAM | 24 B / 16,384 B | 16,360 B |
| Flash sections reported by `idf.py size` | 1,435,792 B | — |
| Application binary / 3 MiB partition | 0x17d1f0 | 0x182e10 (50%) |

## Dynamic allocations

| Consumer | Size | Where | Notes |
|----------|------|-------|-------|
| Runtime configuration slots | 640 × ~156 B ≈ 98 KB, one-time | **PSRAM** | `mp_cfg` allocator installed by `mp_cfg_init`; internal-RAM fallback only if PSRAM allocation fails |
| lwIP connection task stack | 5 KB × sessions | **PSRAM** | `xTaskCreateWithCaps`, freed with `vTaskDeleteWithCaps`; includes the larger event-builder temporary |
| s419 connection task stack | 16 KB × sessions | **PSRAM** | `S419_CONN_TASK_STACK`; sized for wolfSSL RSA hardware-modexp call frames |
| config NVS worker stack | 4 KB | HP SRAM | `mp_cfg_esp.c` serialises all NVS load/save/erase work away from PSRAM-stack connection tasks |
| accept-loop task stack | 4 KB × listener | **PSRAM** | lwIP backend |
| UDP listener task stack | 4 KB × listener | **PSRAM** | future UDP application services |
| event queue | 24 × `sizeof(mp_evt_t)` ≈ 33 KB | **PSRAM** | `xQueueCreateWithCaps`, bounded drop-on-full; 1280 B data payload keeps the full performance snapshot intact |
| performance task stack | 5 KB | HP SRAM | periodic snapshot plus a nested alert event, CPU sampling and alert edges |
| main startup task stack | 8 KB | HP SRAM | nested startup, configuration and NVS calls; released when `app_main` returns |
| serial console task stack | 5 KB | HP SRAM | includes the larger event-builder temporary |
| s419 RX/TX rings | 4 KB + 16 KB per TCB | **PSRAM** (fallback HP) | allocated at SYN, freed early — see below |
| wolfSSH KEX + channel | several KiB per in-flight KEX | **PSRAM for ≥2 KB**, else HP | `XMALLOC_USER` override, see below |
| logger task stack | 8 KB | HP SRAM | sockets and SPIFFS calls, deliberately internal; event/ring line buffers use static single-task storage instead of the stack |
| logger event/ring line buffers | ~5.8 KB, fixed | HP SRAM (`.bss`) | one event line plus replay input/tagged lines and a 512-byte ring read chunk; only the logger task accesses them |
| PSRAM-task reaper | 3 KB | HP SRAM | `mp_reap` in `mp_xport.c`; deletes finished `xTaskCreateWithCaps` connection tasks from another context and frees their PSRAM stack/TCB immediately |

## Runtime resource budgets

Three independent pools dominate runtime capacity. Current values are
reported by `system.perf` and management `status`:

| Pool | Holds | Cost model | Watch |
|---|---|---|---|
| s419 TCBs (PSRAM) | honeypot and management TCP connections | established TCB = `rx_cap + tx_cap` (default 20 KiB); TIME_WAIT releases its rings | `tcb_estab`, `tcb_syn_recv`, `tcb_time_wait`, `tcbs`, `tcb_cap`, `psram_free`, `psram_min` |
| wolfSSL/wolfSSH | SSH KEX working set and channel buffers | tens of KiB per in-flight KEX; gated by `ssh.preauth_max` | `wolf_cur`, `wolf_peak`, `wolf_allocs` |
| Internal SRAM | lwIP, task stacks and small wolf allocations | mostly fixed footprint plus small per-session costs | `heap_free`, `heap_min`, `heap_largest`, `lwip_tcp_pcb`, `lwip_pbuf` and their `*_max` watermarks |

Worst-case s419 ring capacity is approximately `stack.tcbs ×
(stack.rx_cap + stack.tx_cap)`. The defaults are 96 × 20 KiB, about 1.9 MiB
of the 8 MiB PSRAM. Configuration keys are listed in
[`OPERATIONS.md`](OPERATIONS.md#configuration).

## Policy

- **Connection stacks live in PSRAM** (`xTaskCreateWithCaps`). They must
  never call flash/NVS APIs directly because flash operations disable the
  cache; `mp_cfg` therefore routes every NVS load/save/erase through its
  dedicated HP-SRAM worker task, and the logger task stays on HP SRAM for
  its NVS boot counter and SPIFFS ring writes. Connection tasks exit through
  the persistent `mp_reap` worker (`mp_xport_task_exit()`), which deletes
  them from another task context and frees their PSRAM stack/TCB
  synchronously. Do not use `vTaskDeleteWithCaps(NULL)` here: it creates an
  HP-SRAM cleanup task per connection and calls `abort()` if that task cannot
  be allocated, which turned connection churn plus heap pressure into panic
  resets. The logger's SPIFFS ring uses VFS file descriptors rather than
  stdio `FILE` streams, because `fopen()` lazily allocates a picolibc lock
  and also aborts on low-memory failures.
- **wolfSSH allocations are PSRAM-aware.** On ESP-IDF the vendored wolfSSL
  defaults `XMALLOC` to `pvPortMalloc()` (internal only). The sshd component
  defines `XMALLOC_USER` for the wolfSSL/wolfSSH targets and provides
  `XMALLOC`/`XREALLOC`/`XFREE` in `components/mp_ssh_server/mp_wolfmem.c`:
  requests ≥ `MP_WOLFMEM_PSRAM_MIN` (2 KB) try PSRAM first and fall back to
  internal memory, smaller ones stay internal. `mp_wolfmem_anchor()` is
  called from `sshd_start()` to keep the object in the link.
- **The internal reserve** `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL=32768`
  keeps `malloc()` from starving the WiFi/lwIP internal pool.
- **s419 TCB rings are released early, not at TIME_WAIT expiry.** A closed
  connection used to keep its 20 KB rings in PSRAM for the full 60 s
  `TIME_WAIT`/`FIN_WAIT_2`, so connection-churn floods (e.g. `ab` without
  keep-alive) pinned off PSRAM and then made `raw_sendto()` fail with
  `ERR_MEM`. Now `s419_tcb_free_rx()` drops the rx ring when the app
  detaches and `s419_tcb_free_tx()` drops the tx ring once every byte is
  acked, so a lingering TCB costs bytes. A hard cap (`S419_MAX_TCBS = 96`,
  all states) bounds the TCB table; excess SYNs are dropped like a full
  Linux SYN queue. `stats:` reports `tcbs` alongside `sessions`/`psram` so
  a pinned TCB count is visible.
- **Session budget.** With HP SRAM free `F` bytes after static usage and a
  per-session cost `c` (stacks + buffers), the safe budget is roughly
  `min(CONFIG_MICROPOT_MAX_SESSIONS, F / c)`. Keep headroom for a burst of
  KEX working memory; `PREAUTH_MAX` in `mp_ssh_server.c` bounds that.
- Run `idf.py size` after any change to stacks/buffers and compare the
  `HP SRAM` row. Runtime health is on the `stats:` serial line (free/min
  heap, PSRAM, live sessions).
