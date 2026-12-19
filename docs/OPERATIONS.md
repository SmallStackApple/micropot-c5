# Operating MicroPot-C5

This guide covers day-to-day operation on an isolated lab network. For the
initial firmware build see the top-level [`README.md`](../README.md) or
[`BUILD-WINDOWS.md`](BUILD-WINDOWS.md).

## Operations console and first interaction

The default `log.unified=true` transport carries management and structured
events over one authenticated TCP connection to each device's `ctl.port`.
Register the device with `"proto":"stream"` and start the integrated console:

```sh
python3 tools/micropot_web.py --no-collector
```

`--no-collector` disables only the legacy port-9999 listener; unified events
are still written to the combined and per-device JSONL journals. No collector
address, log port or `event_host` is needed in this mode. The connection is
authenticated by the signed `stream` subscription and optional `ctl.admin`
ACL, but it is not TLS encryption; keep it on the isolated lab network.

In `idf.py menuconfig` → *MicroPot-C5 honeypot*, set at least:

- WiFi SSID and password, or the W5500 network settings
- Management address and control PSK
- Primary persona (camera, router, printer or Linux 4.19)

Old firmware always uses the legacy collector. For a standalone capture-only
deployment with new firmware, set `log.unified=false`, configure `log.host`,
`log.port` and `log.tcp`, then run the legacy collector:

```sh
python3 tools/log_collector.py --host 0.0.0.0 --port 9999 --proto both
```

On Windows use `python tools\log_collector.py ...` and allow Python through
Windows Firewall on private networks. Legacy events are appended to
`logs/micropot-YYYYMMDD.jsonl`.

After flashing, the serial log prints the primary address, for example
`honeypot online at 192.168.1.100`. Exercise it with:

```sh
python3 tools/mock_client.py --host 192.168.1.100 --persona camera --mode all
```

Real-client and fingerprint validation examples are in
[`TESTING.md`](TESTING.md).

## Network interfaces

WiFi STA and W5500 SPI Ethernet can run independently or concurrently. Kconfig
controls which drivers are compiled, their default enable state, W5500 pins,
and each interface's DHCP/static-IP configuration. Runtime overrides are
applied on the next boot:

| Key | Values | Purpose |
|---|---|---|
| `net.wifi_on` | `true` / `false` | Enable compiled WiFi support |
| `net.eth_on` | `true` / `false` | Enable compiled W5500 support |
| `net.default` | `wifi` / `w5500` | Default route, legacy getters and alias carrier |
| `net.scope` | `default` / `both` | Serve the primary persona on the default NIC or both NICs |
| `net.wifi_mac`, `net.eth_mac` | unicast MAC / empty | Per-interface complete MAC override |
| `net.mac` | unicast MAC / empty | Legacy override for the default interface only |
| `net.hostname` | string / empty | DHCP hostname override on enabled interfaces |

`default` scope uses lwIP interface binding, including HTTP and FTP PASV, so
DHCP address renewal does not require rebinding listeners. `both` scope serves
the same persona on both physical primary IPs; it does not create a second
persona. Virtual and management aliases remain on the default interface.
At least one interface and the selected default interface must be enabled;
`both` scope requires both. Duplicate physical IPs or MACs are rejected or
reported as configuration errors.

For W5500, configure SPI host, SCLK, MISO, MOSI, CS, INT, RST and clock under
*Network → W5500 SPI Ethernet*. The GPIO defaults are examples, not a promise
about a particular carrier board. INT `-1` selects polling; RST `-1` means no
software-controlled reset. When INT is enabled the firmware installs the
shared GPIO ISR service before driver startup; otherwise link changes fall
back to slow polling and management latency rises sharply. Use 3.3 V logic and common ground. On ESP32-C5,
SPI host id `1` corresponds to `SPI2_HOST`. W5500 static-IP settings are
separate from the existing WiFi static-IP settings.

The serial `status` command lists each enabled interface, its current IP/GW,
the default interface and service scope. Secondary physical interfaces emit
`net.up` events with an `if` field. RSSI is reported as `0` when WiFi is
disabled or has no associated AP.

## Event schema

The collector receives one JSON object per line:

```json
{"v":1,"ts":123456,"boot":7,"seq":1042,"sid":33,"evt":"telnet.login_attempt",
 "proto":"telnet","persona":"ipcam-01",
 "sip":"192.168.1.66","sport":51023,"dip":"192.168.1.100","dport":23,
 "data":{"user":"admin","pass":"12345","result":"fail","attempt":1}}
```

- `ts` is milliseconds since boot.
- `boot` is an NVS-backed boot counter.
- `sid` correlates connect/login/command/disconnect events for one session.
- `persona` identifies the virtual device associated with the session.
- UDP pseudo-sessions keyed by peer are prepared for future UDP services.

Event types include `net.up`, `svc`, `svc.overload`, `telnet.connect`,
`telnet.login_attempt`, `telnet.command`, `telnet.disconnect`, `http.request`,
`http.login_attempt`, `http.notfound`, `ssh.connect`, `ssh.banner`,
`ssh.disconnect`, `ssh.auth_attempt`, `ssh.command`, `ftp.login_attempt`,
`ftp.download`, `system.config`, `system.config_warn`, `system.perf`,
`system.alert`, `log.dropped` and `log.stream`.

Notable fields and behaviour:

- `telnet.disconnect.reason` is one of `logout`, `reboot`, `timeout`,
  `closed`, `auth_failed` or `send_error`.
- `ssh.banner.client` holds the client version string.
- `svc.overload` is emitted when `CONFIG_MICROPOT_MAX_SESSIONS` is exhausted.
- `system.perf` provides periodic history for memory, session, TCB, radio,
  temperature and log watermarks. The reporting interval is `perf.int_ms`
  (milliseconds, default 60000; 0 disables, minimum nonzero 500, maximum
  3600000); it can be changed from the Running centre selector or raw
  configuration and wakes the sampler immediately without a reboot. Legacy
  `perf.int_s` overrides in NVS are migrated once at boot. Management `status`
  uses the same `mp_perf_snapshot()`
  sampler, so its current values do not depend on a collector or a recent
  performance event; see [`MEMORY.md`](MEMORY.md).

`system.perf` fields are grouped as follows. Session/SYN/retransmit/RST,
byte/error, collector-failure and wolfSSL allocation counters are cumulative
since boot; use differences between samples for rates. `log_dropped` retains
the logger's pending drop-report semantics, while `tick_delta` and CPU% are
per-interval measurements.

| Area | Fields |
|---|---|
| Internal/PSRAM memory | `heap_free`, `heap_min`, `heap_largest`, `psram_free`, `psram_min` |
| Sessions and TCBs | `sessions`, `sessions_accepted`, `session_overloads`, `tcbs`, `tcb_cap`, `tcb_estab`, `tcb_syn_recv`, `tcb_time_wait` |
| s419 traffic | `syn_rx`, `syn_dropped`, `s419_accepts`, `retransmits`, `rst_sent`, `s419_rx_bytes`, `s419_tx_bytes`, `s419_tx_errors` |
| wolfSSL and lwIP | `wolf_cur`, `wolf_peak`, `wolf_allocs`; `lwip_tcp_pcb`, `lwip_pbuf` and their `*_max` pool watermarks |
| Collector health | `log_dropped`, `log_queued`, `log_send_failed`, `log_reconnects` |
| System/radio | `uptime_s`, `task_count`, `reset_reason`, `cpu_mhz`, `cpu_pct_x10`, `rssi`, `temp_c_x10`, `rx_age_ms`, `tick_delta` |

`heap_largest` detects fragmentation that a healthy total-free figure can
hide. `cpu_pct_x10` is whole-system busy percentage times ten over the last
sampling interval (zero until two samples exist); the esp_timer-backed
FreeRTOS run-time stats are enabled in `sdkconfig.defaults`. `rx_age_ms` is
`-1` before any inbound packet, and `temp_c_x10` is `-1270` when unavailable.
s419 byte counters cover valid inbound TCP IPv4 packets and all successful
engine output; the 64-bit diagnostic snapshots can very rarely tear while the
tcpip thread updates them.

Alerts use `system.alert` with `kind`/`value`: `heap_min`, `psram_min`,
`temp_high`, `tcb_near_cap` (15/16 of the configured TCB ceiling),
`tcpip_tick_stalled` (two consecutive zero heartbeat deltas) and
`log_dropped`. Thresholds are `perf.heap_kb`, `perf.psram_kb` and
`perf.temp_warn_c` (0 disables the temperature alert). Temperature, TCB and
heartbeat alerts re-arm after recovery. Internal-heap and PSRAM minimum
watermarks never recover on their own, so those alerts are once per boot
unless their configured threshold is subsequently lowered.

Console event echo is disabled by default (`CONFIG_MICROPOT_LOG_CONSOLE`).
Normal ESP-IDF diagnostic logs remain enabled. When event echo is enabled,
it shares a bounded local queue with diagnostic logs; a full queue drops
local log fragments and reports the count. Collector delivery is independent
of local console drops and remains the primary event sink.

## Configuration

Configuration has two layers:

- **Build time:** `menuconfig`, `main/Kconfig.projbuild` and
  `sdkconfig.defaults` provide WiFi, network, service-port, session, persona,
  virtual-device, management and logging defaults.
- **Runtime:** `mp_cfg` stores validated overrides in NVS namespace `mpc`.
  Runtime values win over Kconfig defaults. Changes are persisted and audited
  with `system.config` events.

Keys marked `needs_reboot` are stored remotely but applied only after the
`reboot` command. Other keys take effect immediately.

| Live-immediate keys | Reboot-applied keys |
|---|---|
| `log.console`, `perf.int_ms`, `perf.heap_kb`, `perf.psram_kb`, `perf.temp_warn_c` | `wifi.ssid`, `wifi.pass`, `net.*` interface/MAC/hostname keys |
| `cred.root`, `cred.admin` (shadow re-hashes on change) | `persona` (empty = Kconfig default) |
| `ctl.psk`, `ctl.admin` | `port.telnet`, `port.http`, `port.ssh`, `port.ftp` |
| `ssh.preauth_max` (1–8 pre-auth connections; KEX compute is serialized) | `vdev1..7.ip/persona`, `mgmt.ip`, `ctl.port` |
| `sess.idle_s` (0 = disabled) | `log.host`, `log.port`, `log.tcp` |
| `probe.enabled` (default off), `probe.int_s` | `log.queue` (8–128), `log.ring` (SPIFFS spillover) |
| | `stack.tcbs`, `stack.synrecv`, `stack.rx_cap`, `stack.tx_cap` |

`stack.rx_cap` also shapes the advertised TCP window and therefore the
fingerprint. Change it deliberately. `sess.idle_s` reaps parked connections
and emits `session.reaped`; its default of zero matches a normal sshd that
does not impose this application-level timeout.

### Persona overlays and recommended presets

Each built-in persona has a stable short namespace: `cam` (`ipcam-01`),
`rtr` (`router-01`), `prt` (`printer-01`) and `lnx` (`linux-419`). The static
persona/brand definitions remain the recommended baseline. Scoped NVS values
override that baseline without changing the shared brand tables.

| Setting | Example keys | Purpose |
|---|---|---|
| Base preset | `cam.preset` | `recommended`, `minimal` or `full` |
| Identity | `cam.host`, `cam.wire` | Hostname and wire/fingerprint profile |
| Services | `cam.on.http`, `cam.port.http` | Per-persona service switch and port |
| Telnet | `cam.tn.banner`, `cam.tn.login`, `cam.tn.pwprompt`, `cam.tn.prompt`, `cam.tn.retries` | Login and shell presentation |
| SSH | `cam.ssh.banner`, `cam.ssh.linger` | Protocol identity and banner-level timing |
| HTTP | `cam.http.server`, `cam.http.realm`, `lnx.http.name` | Server identity and realm |
| FTP | `lnx.ftp.version`, `lnx.ftp.maxcli`, `lnx.ftp.maxip` | Greeting and per-persona limits |
| Credentials | `cam.cred.root`, `cam.cred.admin` | Write-only, secret persona credentials |
| Fingerprint | `cam.fp.ttl`, `cam.fp.mss`, `cam.fp.wnd`, `cam.fp.ws`, `cam.fp.df`, `cam.fp.ipid0` | Per-persona stack419 wire overrides |

All scoped keys require a reboot. Empty string overrides inherit the brand
value. A scoped port wins over legacy `port.*`; otherwise the legacy global
value remains the fallback. `full` enables every service supported by the
brand, preferring `httpd/sshd` over legacy `http/ssh` on Linux. `minimal`
keeps HTTP for embedded devices and SSH for Linux. Explicit per-service
switches still win over the selected preset.

### Device slots and independent service releases

The Web UI's **Slots** tab treats the primary address and `vdev1..7` as device
slots. A slot composes three independent choices:

- **Identity:** brand, hostname and credentials. The brand does not select the
  service implementation.
- **Wire profile:** the L3/L4 fingerprint and its optional overrides.
- **Service instances:** an implementation/version and a listening port.

Built-in personas remain reference configurations: their recommended services,
ports and identity are used unless explicitly overridden. Use **Restore
reference configuration** to reapply `recommended` and clear extra services.
Custom `u1`..`u4` profiles can be staged before they are enabled or bound to a
slot. All of these changes are reboot-applied.

The service catalog is identity-independent. A release spec is
`implementation[@version]`; omitting the version selects the reference release.
Built-in examples include Apache `2.4.38`/`2.4.49`, OpenSSH
`7.9p1`/`8.4p1`, Dropbear `2012.55`/`2014.63` and vsftpd `3.0.3`. Release
profiles describe the behaviour exposed by the shared protocol engine; an
alternate version is not a claim to reproduce every internal change or
vulnerability of that upstream release.

The four legacy provider keys remain the first four service slots. Four extra
bounded slots per persona allow repeated protocol kinds:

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

For every persona, `s1..s4` accepts a release spec and `s1.port..s4.port`
accepts `0..65535`; zero inherits `port.<kind>` and then the release default.
An empty spec disables the extra slot. Existing `brand[/behaviour]` values and
NVS data retain their old meaning, and upgrading does not add listeners unless
an extra slot is configured.

Use `services` to inspect the paged release catalog and `instances` to inspect
resolved instances (including repeated kinds). Both replies contain `items` and
`next`; pass `next` back as the value until it is zero. The serial `services`
command prints the same catalog, while `personas` displays all eight possible
service slots per profile.

There are deliberate resource and provider boundaries: at most 24 service
instances can start globally, `(vaddr, port)` conflicts are rejected, and the
stack419 listener budget also applies. The legacy `mp_http_ui` providers are
single-instance and primary-address-only. Real SSH instances now own separate
wolfSSH contexts, protocol identifiers and host-key settings; the global KEX
mutex and pre-auth ceiling still protect shared memory. FTP control listeners
can be repeated, but all instances share the bounded PASV pool.

### Custom personas and cross-brand services

`u1`..`u4` are independent, reboot-applied persona slots. They are always
visible in the configuration schema so they can be staged while disabled. The
built-in `ipcam-01`, `router-01`, `printer-01` and `linux-419` profiles are
preset templates rather than a separate service model.

Base slot keys:

| Key | Purpose |
|---|---|
| `u1.enable` | Allow activation and vdev binding after reboot |
| `u1.id` | User-visible persona id (default `custom-1`) |
| `u1.brand` | Base brand for OUI, hostname and coherence warnings |
| `u1.host`, `u1.wire` | Hostname and wire/fingerprint profile |
| `u1.net` | Primary exposure: `wifi`, `eth`, `both`, or empty = global |
| `u1.wmac`, `u1.emac` | Per-interface MAC defaults for this primary persona |

Each canonical service kind (`telnet`, `http`, `ssh`, `ftp`) has one provider
and one port:

```text
u1.telnet=hikvision_ipcam/telnet
u1.http=linux_419/httpd
u1.ssh=linux_419/sshd
u1.ftp=linux_419/ftpd
u1.telnet.port=2323
u1.http.port=8080
u1.ssh.port=2222
u1.ftp.port=2121
```

A provider is `brand` or `brand/behaviour`. Without a suffix, the registry
prefers `httpd`/`sshd` when available, otherwise the brand's native
implementation. An empty provider disables that service for a custom profile;
for built-in profiles it keeps the existing recommended/preset behaviour.
These canonical keys select one implementation per protocol; use `s1..s4`
when the same protocol kind needs additional instances. `uN.id` and `persona` may be staged
together: the staged enabled id is accepted and becomes active on the next
boot.

Example: stage a camera-branded host with Hikvision Telnet, Apache, OpenSSH and
vsFTPd, exposed on both physical NICs:

```text
set u1.id lab-cam
set u1.brand hikvision_ipcam
set u1.host LAB-CAM
set u1.wire linux419
set u1.net both
set u1.wmac 02:11:22:33:44:55
set u1.emac 02:66:77:88:99:aa
set u1.telnet hikvision_ipcam/telnet
set u1.http linux_419/httpd
set u1.ssh linux_419/sshd
set u1.ftp linux_419/ftpd
set u1.enable true
set persona lab-cam
reboot
```

Global `net.wifi_mac` and `net.eth_mac` overrides take precedence over
`uN.wmac`/`uN.emac`; on the default interface the legacy `net.mac` also wins
unless the exact per-interface key was explicitly set. Exposure chooses the
primary service interface; it does
not move vdev aliases or the management plane off the configured default
interface. A WiFi STA and one W5500 interface each have one physical MAC, so
multiple IP aliases on the same interface necessarily share that MAC.

Use the serial console:

```text
personas
preset ipcam-01 recommended
schema cam.
set cam.host IPCAM-LAB
set cam.port.http 8080
set cam.fp.ttl 32
reboot
```

The same operations are available through the signed client:

```sh
python3 tools/micropotctl.py --host <mgmt-ip> --psk ... personas
python3 tools/micropotctl.py --host <mgmt-ip> --psk ... schema cam. 0
python3 tools/micropotctl.py --host <mgmt-ip> --psk ... preset ipcam-01 minimal
python3 tools/micropotctl.py --host <mgmt-ip> --psk ... set cam.fp.ttl 32
```

`schema`, `personas`, `services` and `instances` return `items` and a numeric
`next` offset; pass `next` back until it is zero. `services` lists available
implementation/version releases and `instances` lists resolved per-persona
service slots. `list` without a prefix
retains its legacy global-only response so existing Web/UDP clients do not
overflow. Use `list cam.` to inspect one persona namespace. Secrets remain
redacted in `list`, `schema`, audit events and logs.

Fingerprint overrides apply to stack419-managed sessions, closed-port RST,
ICMP and UDP responses. ISN secrets/counters and ICMP IP-ID state are held per
virtual device, including FTP PASV connections. Global TCB/ring/session
budgets are intentionally not per-persona. TCP timestamps are not exposed as
an override until the engine implements timestamp generation and PAWS.
Vendor `mp_http_ui` pages still use lwIP; their socket responses do not
inherit stack419 fingerprint overrides.

Optional ICMP/ARP link probes are compiled in only when enabled in Kconfig
and remain silent by default because periodic probes are unlike normal host
traffic.

See [`MEMORY.md`](MEMORY.md) for the connection, TCB and wolfSSH budgets.

## Management plane

The control service uses a dedicated virtual-device address (`mgmt.ip`) with
no honeypot persona attached. It never shares a honeypot IP. It answers signed
requests only from `ctl.admin`; `0.0.0.0` disables the source-address
restriction but still requires the PSK. Other sources see a host with closed
ports and a filtered control port.

The channel accepts one request per UDP datagram or TCP line:

```text
id=1 ts=1730000000 cmd=set k=log.port v=514 mac=<hmac-sha256>
```

The HMAC-SHA256 key is `ctl.psk`; the signed message is everything before
` mac=`. Timestamps are monotonic per boot. Replies are JSON.

### Unified management and event stream

A web registry entry with `"proto":"stream"` opens persistent TCP to the same
`host`/`port` and sends a normally signed `cmd=stream` request. After the
`{"id":N,"ok":true,"result":"ready"}` response, the connection multiplexes
ordinary `id` responses and newline-framed JSON events containing `evt`.
Requests can continue on that connection while the logger task pushes events.
Only one event subscriber is active per device; other signed management
clients retain their existing UDP or TCP behaviour. UDP cannot subscribe.

The firmware mutex serialises complete response and event frames. The PC's
single reader matches replies by request ID rather than arrival position and
never writes management replies to JSONL. Events received before subscription
acceptance are held until authentication succeeds and discarded on rejection.
Device journals use the authenticated registry identity directly, even when
two nodes have the same source address; `event_host` is not consulted.

`status.log_unified` reports the configured transport and `status.log_stream`
reports whether a subscriber is active. A `system.log.stream` event marks a
new subscription and triggers replay of the offline ring. Setting
`log.unified=false` selects the legacy `log.host`/`log.port` transport and
causes stream subscription to fail explicitly.

Use the Python client for ordinary one-shot management:

```sh
python3 tools/micropotctl.py --host <mgmt-ip> --psk ... status
```

It supports `--tcp`, `--raw` and the commands `ping`, `status`, `tasks`,
`list`, `get`, `set`, `unset`, `schema`, `personas`, `preset`, `reset`,
`log.stats`, `log.test` and `reboot`.

`tasks [OFFSET]` returns task name, state, priority, minimum free stack
(`stack_hwm`, bytes) and cumulative run time (`runtime_us`, esp_timer units).
It is paginated like `schema`: pass the returned nonzero `next` value as the
offset. The 32-bit `runtime_us` counter wraps after about 71.6 minutes; the
periodic CPU sampler handles that wrap when calculating its interval delta.
Keeping these details on demand avoids enlarging every periodic perf event
with a variable-length task list.

The serial `micropot>` REPL provides configuration and status commands without
HMAC as a local rescue path. Serial event commands are named `logstats` and
`logtest` (control protocol: `log.stats` and `log.test`). Use `help` to list
the serial commands. The default PSK `change-me` emits a
`system.config_warn` event at boot and should be replaced.

### Serial console

The cyan prompt follows the latest log output. In ANSI mode, incoming logs
temporarily erase the edit area, print above the prompt, then restore the
input and its logical cursor position, including wrapped lines. Ordinary
typing at the end of a line avoids a full redraw when possible.

- `help [command]` shows usage; Tab completes commands, keys and supported
  values, or lists candidates. Up/Down browse up to 32 in-memory commands
  while preserving the current draft.
- Left/Right, Home/End and Delete edit the line. Ctrl-A/E move to its
  beginning/end, Ctrl-U clears it, Ctrl-K deletes its remaining suffix,
  Ctrl-W removes the previous word and Ctrl-C cancels.
- `quiet on` pauses local logs; `quiet off` resumes them. This setting lasts
  until reboot and does not change collector delivery or persisted config.
- `terminal auto` probes ANSI support; `terminal ansi` forces editing and
  `terminal plain` selects a basic prompt. Ctrl-L clears and redraws the
  ANSI terminal and probes the width again after a resize. The fallback
  width is 80 columns; supported ANSI widths start at 20 columns.
- Lines are limited to 255 bytes. Overlong input is discarded through
  Enter or Ctrl-C so a truncated command cannot execute. CR, LF and CRLF
  submissions are accepted. Editing and column calculations assume ASCII.
- Secret-valued `set` commands are excluded from history; characters typed
  at the console are still visible on screen.

Local output uses an 8 KiB queue and batches up to 1 KiB at roughly 50 ms
intervals. Partial log lines may wait 100 ms before being displayed. A single
formatted diagnostic fragment is limited to 1023 bytes with a truncation
marker. In plain mode, logs wait until the current input is submitted or
cancelled, including while the prompt is idle; no ANSI redraw is attempted.
`list [prefix] [--overrides]` filters configuration keys; `*` marks overrides
and `[reboot]` marks changes that require restart.

## Integrated operations web UI

`tools/micropot_web.py` is the compatibility entry point for the FastAPI and
React operations console. The Python collector, per-device JSONL journals,
live performance cache and signed management protocol remain in the same
process. Install the server requirements and build the bundled frontend once:

```sh
cp tools/devices.example.json tools/devices.json   # edit hosts + PSKs
python3 -m pip install -r tools/requirements-web.txt
npm --prefix web ci
npm --prefix web run build
python3 tools/micropot_web.py                      # http://127.0.0.1:8080
```

On Windows, use `copy` instead of `cp` and `python` instead of `python3`.
The built assets are served from `web/dist`; the service does not use a CDN.
Node.js 22+ is needed on the build machine. For offline deployment, copy the
complete `web/dist` directory and install the pinned Python requirements from
a prepared wheel directory (`pip install --no-index --find-links <wheels> -r
tools/requirements-web.txt`). Node and npm are not required on the runtime
host. The default bundle path is relative to the project, independent of the
launch directory; `--static-dir <path>` selects another build location. Keep
the frontend bundle and backend from the same checkout. If `/` returns 404,
check that `web/dist/index.html` exists and rebuild or correct `--static-dir`.

Existing registries, `${ENV_VAR}` PSKs and CLI flags remain supported. The
backend polls each device independently; signed commands for one device are
serialized. Two consecutive polling failures mark a device offline, retaining
the last successful snapshot. Task snapshots are read only when requested.
The **Running centre** shows the live management snapshot, performance history,
recent events and common actions together. **Device configuration** owns
personas/services; **System settings** owns log, performance, network and
management keys, with advanced raw configuration and destructive operations
behind secondary controls. Sending a test event refreshes the recent-event
view and highlights the received `log.test` event.
Configuration writes are applied one key at a time. A partial failure keeps
unsaved edits visible and reports how many keys succeeded; it does not roll
back successful writes. Check the remaining edits before retrying. Reboot
requires confirmation; reset and registry removal require the device name.
The log view follows byte cursors and keeps at most 2,000 loaded events;
JSONL/CSV export downloads the entire selected file. Performance history is
bounded to 120 recent `system.perf` events. Missing old-firmware metrics remain
unavailable rather than becoming zero.

The combined journal remains `logs/micropot-YYYYMMDD.jsonl`. Both unified
streams and the embedded legacy collector write device-isolated journals under
`logs/devices/<device-name>/`. Unified streams use their authenticated device
identity and need no `event_host`. For legacy collection, set each registry
entry's `event_host` to the node's primary/source IP (normally the address
printed as `honeypot online`), which may differ from its management alias in
`host`. With one registered node, an unmatched legacy source can fall back to
that node; with multiple nodes, ambiguous events are counted as unmatched and
are never assigned by guesswork. The running centre reports this counter for
legacy diagnostics; unified events do not increment it.

Use the collector options to change its defaults:

```sh
python3 tools/micropot_web.py --collect-host 0.0.0.0 --collect-port 9999 \
    --collect-proto both --log-dir logs
```

To retain the former two-process deployment, set `log.unified=false`, use
`udp`/`tcp` registry entries, start `log_collector.py` normally and pass
`--no-collector` to the web UI. With no unified devices, the UI reads each
entry's existing `logs` directory directly; the standalone collector does not
create per-device journals. With unified devices, `--no-collector` merely
suppresses the legacy listener and the web process still writes their journals.

The UI binds `127.0.0.1` by default. LAN exposure requires an explicit bind
address and a token:

```sh
python3 tools/micropot_web.py --bind 0.0.0.0 --token <secret>
```

`MICROPOT_WEB_TOKEN` can supply the token through the environment. A device
PSK written as `"${ENV_VAR}"` is read from the environment instead of stored
directly. `tools/devices.json` is git-ignored.

## Logging reliability

The default unified stream is connection-oriented: a missing subscriber or a
send failure activates the same SPIFFS ring spillover used by legacy TCP.
Successful delivery after reconnection drains oldest-first replay frames.
Legacy UDP logging is best effort and cannot detect a silently dead collector;
use `log.tcp=true` with `log.unified=false` only when retaining the separate
legacy transport. Logging uses bounded connect/send timeouts so an unreachable
peer cannot stall honeypot sessions.

The fake filesystem is currently read-only. Uploads are simulated rather
than persistently stored; see [`ROADMAP.md`](ROADMAP.md).
