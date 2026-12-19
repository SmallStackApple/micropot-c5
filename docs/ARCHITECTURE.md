# MicroPot-C5 architecture

MicroPot-C5 is a resource-constrained, multi-virtual-device honeypot for the
ESP32-C5 (module N16R8: 16 MB flash + 8 MB PSRAM). It emulates a set of
plausible devices on an isolated lab network, each exposing brand-coherent
network services and emitting structured JSON events to a PC collector.

This document describes the internal layering. For build instructions see the
top-level [`README.md`](../README.md); for configuration and management see
[`OPERATIONS.md`](OPERATIONS.md); for extending with new brands or protocols
see [`EXTENDING.md`](EXTENDING.md).

## Layering

```
                    +-------------------------------------+
   persona          |              mp_core                |
   (instance)  ---> |  service registry                   |
                    |  brand registry (open, keyed by     |
                    |    protocol name)                   |
                    |  mp_xport: transport backends        |
                    |  global session budget               |
                    +-------------------------------------+
                          ^                  ^
        brand-agnostic    |                  |  brand modules (data + hooks)
   +----------------------+                  +--------------------------+
   |        |        |         |                                     |
mp_telnet mp_http_ui mp_ssh_banner mp_apache mp_ssh_server mp_ftpd
                                                    mp_brand_hikvision
                                                    mp_brand_router
                                                    mp_brand_printer
                                                    mp_brand_linux419
                                                    (+ fs + host keys)
   mp_stack419: Linux 4.19 wire behaviour (raw-PCB TCP/IP)
       ^
       |
   mp_log: generic event bus --signed TCP stream--> micropot_web.py
                (legacy UDP/TCP --> log_collector.py when log.unified=false)
```

Two invariants keep the system extensible:

- **Services are brand-agnostic interpreters.** Vendor bytes live only in
  brand tables. `mp_brand.h` names no protocol; brands publish behaviours in
  an open `{"proto", behavior}` table and services look theirs up with
  `mp_brand_behavior(brand, "telnet")`.
- **The event bus is protocol-agnostic.** Services emit events via
  `mp_evt_begin/str/int/bool/send`; `mp_log` knows no event names.

## Components

| Path | Responsibility |
|------|----------------|
| `components/mp_core` | service registry with canonical legacy bindings plus four identity-independent release slots per persona, versioned behavior catalog, `mp_xport` transport abstraction + lwIP backend, global session budget, built-in presets plus four runtime persona slots, persona overlays, brand/wire registries, virtual devices, alias input diversion and UDP listener |
| `components/mp_stack419` | Linux 4.19 TCP/IP behaviour engine: raw-PCB intercept, per-persona parameters, per-vdev ISN/IP-ID state, mini TCP session machine, `s419` xport backend |
| `components/mp_cfg` | typed/validated runtime configuration, self-describing schema metadata and NVS persistence |
| `components/mp_ctl` / `mp_cli` | signed remote control channel, authenticated TCP event multiplexing and local serial rescue CLI |
| `components/mp_log` | generic event bus: builder (`mp_evt`), FreeRTOS queue, management-stream sink or legacy UDP/TCP transport, NVS boot counter |
| `components/mp_perf` | shared memory/network/CPU/task snapshot, serial health line and structured runtime history/alert events; `mp_ctl status` and `system.perf` use the same sampler, with on-demand per-task details in `mp_ctl tasks` |
| `components/mp_net` | WiFi STA and/or W5500 Ethernet, per-interface state, default-route/scope selection, static IP, MAC/hostname spoofing |
| `components/mp_linekit` | line reader (echo/backspace/IAC), send helpers, canned-command lookup |
| `components/mp_linuxfs` | fake filesystem primitives (static tree, lookup, path normalisation) |
| `components/mp_linuxsh` | bash-flavoured shell: real cwd, fs commands, live ifconfig/ip/route, wget/curl URL harvest |
| `components/mp_telnet` | Telnet honeypot interpreter (canned or shell-hook driven) |
| `components/mp_http_ui` | HTTP management-page honeypot for the vendor brands (`esp_http_server`/lwIP) |
| `components/mp_apache` | Apache/2.4.38-style HTTP server on `mp_xport` |
| `components/mp_ssh_banner` | banner-level SSH honeypot (client-banner harvester) |
| `components/mp_ssh_server` | real SSH-2.0 transport (wolfSSH), OpenSSH 7.9p1 identity, password capture + shell |
| `components/mp_ftpd` | vsftpd 3.0.3-style FTP honeypot, read-only fs, PASV pool |
| `components/brands/mp_brand_*` | vendor behaviour tables (HIKVISION camera / TP-LINK router / HP printer / Linux 4.19 server) + fake trees + SSH host keys |
| `main` | Kconfig + boot sequence |
| `tools` | FastAPI/Uvicorn backend and React/Vite operations console, integrated collector/observability/management service, standalone collector and CLI, mock attacker, golden regression check, key generation |
| `test/host` | host unit tests for the pure sources (no hardware needed) |
| `web` | React/TypeScript operations console with Vite, TanStack Query, React Router and on-demand Recharts; production output in `web/dist` |
| `test/pc` | offline collector/journal and FastAPI regression tests, plus isolated UI review fixtures |

## PC operations service

`tools/micropot_web.py` retains the CLI and compatibility helpers. It starts
one Uvicorn process using `tools/micropot_web_app`:

- `app.py` owns application lifespan, authentication, bounded request bodies,
  same-origin mutation checks, response security headers, API routes and SPA
  assets. Unknown API/asset paths remain errors; extensionless frontend routes
  fall back to the built `index.html`.
- `store.py` owns registry persistence, redacted snapshots, event attribution,
  alerts and per-device command locks. Registry environment PSK references are
  preserved on disk; state responses omit the PSKs.
- `poller.py` supervises independent device tasks. Blocking signed management
  requests run in worker threads; commands to the same device are serialized.
  Polling retains the last good snapshot and marks offline after two failures.
  Task details and paginated configuration are requested on demand.
- `stream.py` owns one authenticated persistent connection per `stream` device.
  Its sole reader dispatches responses by request ID and event frames by `evt`;
  sends are serialized and disconnects fail all pending waiters before reconnect.
- `journals.py` bounds JSONL/performance reads, advances byte cursors only over
  complete lines and streams exports. The embedded collector retains combined
  journals and routes device copies by the registered event source IP.

The browser queries cached state at the configurable 1/2/5/10-second interval
(default two seconds) and performs explicit
management operations through `/api/dev/<name>`. Configuration writes are
sequential and retain failed/unattempted edits after partial success. Logs use
incremental byte cursors and a 2,000-event client window. Chart code loads only
when performance samples exist. Fonts and design assets are served locally;
the runtime needs no CDN, Node process or frontend development server.

The existing `/api/state`, `/api/dev/<name>/{status,slots,cfg,perf,logs,export,cmd,delete}`
and `/api/devices` routes retain their response envelopes. On-demand tasks use
`/api/dev/<name>/tasks`; authenticated API metadata is available at
`/api/openapi.json`. The browser sends `X-Token`; query-token support remains
for compatible callers. Firmware configuration and the HMAC wire protocol
are unchanged by this web layer.

## Transport abstraction (`mp_xport`)

Portable protocol services do not touch sockets directly. A connection is an
opaque `mp_conn_t` with `recv`/`send`/`shutdown`/`release` ops; listeners are
registered through the active backend. The vendor `mp_http_ui` server is the
current exception: it uses `esp_http_server` and is primary-IP-only. Two
`mp_xport` backends exist:

- **`lwip`** (default): BSD sockets on lwIP. Used by the vendor brands and
  the logger's legacy collector traffic when `log.unified=false`.
- **`s419`**: the Linux-4.19 wire engine. Used by the `linux-419` persona so
  that nmap `-O` sees a genuine 4.19 fingerprint.

With two physical interfaces, `default` scope binds socket listeners and HTTP
to the selected lwIP netif. `both` scope lets stack419 recognize both physical
primary IPs and uses `raw_sendto_if_src()` so replies egress the netif owning
the packet's source address. Aliases are intentionally not physical endpoints:
they remain on the default netif and use its MAC for ARP and packet output.

Every backend draws from one global session budget
(`CONFIG_MICROPOT_MAX_SESSIONS`), so a flood cannot exhaust heap regardless
of which stack carries the connection. Excess connections are accepted and
closed immediately and reported as `svc.overload`.

## Event model

By default `mp_ctl` installs an authenticated stream sink in `mp_log`. The sink
runs in the logger task and a mutex serializes its writes with management
responses on the same `mp_conn_t`. No subscriber or a failed send enters the
existing offline ring; a successful `stream` subscription emits `log.stream`
and starts replay. Legacy `log.unified=false` bypasses this sink and retains the
original UDP/TCP collector socket.

One JSON object per line, framed with `\n`. The logger task stamps `ts`/`seq`
and wraps the `mp_evt_t` payload:

```json
{"v":1,"ts":123456,"boot":7,"seq":1042,"sid":33,"evt":"telnet.login_attempt",
 "proto":"telnet","persona":"ipcam-01",
 "sip":"192.168.1.66","sport":51023,"dip":"192.168.1.100","dport":23,
 "data":{"user":"admin","pass":"12345","result":"fail","attempt":1}}
```

`sid` correlates the connect/login/command/disconnect events of one attacker
session. `persona` comes from the session (stamped by the transport from the
listener config); system events fall back to the global value set by
`mp_log_set_persona()`. Each virtual IP can therefore emit events for its own
persona. Event names and operational fields are listed in
[`OPERATIONS.md`](OPERATIONS.md#event-schema).

## Boot sequence (`main/micropot_main.c`)

1. Initialise NVS and `mp_cfg`, then register management configuration keys.
2. Register brands and wire profiles, materialise custom persona slots
   `u1`..`u4`, register every profile's overlays/providers/fingerprints,
   resolve the runtime/Kconfig primary persona and load the virtual-device
   table.
3. Resolve the primary brand, then call `mp_net_init()` to apply its OUI and
   persona hostname and bring up WiFi and/or W5500 before any socket exists.
   Bind primary listeners to the default interface unless scope is `both`.
4. Install `mp_vif` alias input handling on the default netif and initialise `mp_log` (boot
   counter, queue and logger task).
5. Resolve per-persona stack419 parameters, initialise every referenced wire
   profile, select the primary transport backend and register service-port
   configuration and service operations. Each vdev receives independent
   fingerprint runtime state before listeners start.
6. Wait for the primary IP, emit `net.up`, start matching service instances
   and emit `svc` events.
7. Start the dedicated management service and serial CLI; emit virtual-device
   inventory and configuration-coherence warnings.
8. Start `mp_perf` and, only when compiled in, the optional link-probe task.
