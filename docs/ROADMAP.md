# Roadmap

This roadmap describes the current tree, not the original phase-1 plan.
Implemented items still require the hardware validation matrix appropriate to
each change; see [`TESTING.md`](TESTING.md).

## Completed baseline

### Single-device honeypot

- Brand-driven HIKVISION camera, TP-LINK router, HP printer and Linux 4.19
  personas on a primary IPv4 address.
- Telnet, HTTP, FTP, banner-level SSH and real SSH-2.0 services.
- Brand-agnostic service interpreters and a protocol-agnostic JSON event bus.
- UDP/TCP collection, bounded queues and a shared session-overload budget.

### Multiple virtual devices

- Primary address plus up to seven configurable IPv4 persona aliases and a
  dedicated management address.
- Per-session persona attribution and per-`(vaddr, port)` listener matching.
- Alias ARP/input diversion through `mp_vif` and the lwIP input hook.
- Independent persona and wire-profile binding per virtual device.
- Runtime primary-persona selection and NVS-backed alias configuration.

### Runtime management and observability

- Validated NVS configuration with live/reboot-applied keys and audit events.
- Signed UDP/TCP control channel, serial rescue CLI and multi-device web UI.
- Runtime performance events and heap, PSRAM, TCB and session watermarks.
- Configurable log queue, TCP transport and SPIFFS spillover controls.

### Linux 4.19 wire and application behaviour

- Raw-packet stack419 engine with `s419` transport, mini TCP session machine,
  Linux-oriented ISN/options/reset/ICMP behaviour and bounded TCB resources.
- Apache, OpenSSH and vsftpd-compatible application identities over the
  engine, plus a bash-flavoured shell and read-only fake filesystem.
- PSRAM-aware task, ring and wolfSSH allocation policies.

## Remaining work

### Writable filesystem overlay

Implement the existing `mpfs_overlay_*` interface with a LittleFS-backed
`storage` partition. Make lookup and directory enumeration consult the
overlay, then connect shell redirection/downloads and FTP write commands.
Define per-persona isolation, quotas and reset/retention behaviour before
enabling persistent attacker artefacts.

### UDP application services

`mp_udp_listener` provides the listener and pseudo-session groundwork. Add
and register the first brand behaviours (for example DNS, SNMP or SSDP), then
extend event correlation and regression fixtures for UDP interactions.

### HTTP convergence (optional simplification)

Vendor `mp_http_ui` pages still use `esp_http_server` and serve only the
primary address, while `mp_apache` runs on `mp_xport`. A unified transport
path would make per-alias vendor HTTP possible, but must preserve existing
brand login pages and behaviour. This is an architectural simplification,
not a prerequisite for the current alias support.

### Hardware validation and maintenance

- Repeat golden event-stream checks after protocol or registry changes.
- Re-run nmap `-O`/`-sV`, SSH algorithm, FTP and credential-interaction checks.
- Exercise SSH pre-auth, connection churn, log outages and session floods
  while recording resource watermarks.
- Revisit static memory figures and pinned wolfSSL/wolfSSH patch anchors when
  dependencies or ESP-IDF versions change.

## Later ideas

- Attacker-uploaded artefact inspection and persistence simulation.
- More brands and protocols per persona; per-persona clock drift.
- Richer PC-side correlation and analysis over JSONL event streams.
- Automated integration tests for the control channel and web UI.
