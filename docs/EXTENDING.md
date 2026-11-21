# Extending MicroPot-C5

The design goal is that a new brand or a new protocol is a pure add-on: no
edits to shared core code. This document is the checklist.

## Add a brand

1. Create `components/brands/mp_brand_xxx/` with the same shape as an
   existing one (`mp_brand_hikvision`, `mp_brand_router`, `mp_brand_printer`,
   `mp_brand_linux419`).
2. Implement `mp_brand_xxx.c`:
   - an `mp_brand_meta_t` with `id`, vendor/model/firmware strings, the DHCP
     `hostname` and a vendor `mac_oui` (first octet must be even);
   - one `mp_brand_behavior_entry_t` per protocol you emulate, in the open
     `{"proto", behavior}` table terminated by `{NULL, NULL}`;
   - an optional `init` hook (e.g. to install the fake fs or host keys).
3. Add the protocol behaviour structs your services define (e.g.
   `mp_telnet_behavior.h`); brand data lives here, not in the service.
4. List the component in `main/CMakeLists.txt` `REQUIRES` and register it in
   `register_all()` in `main/micropot_main.c`.
5. Add a persona entry in `components/mp_core/mp_persona.c` (id, brand id,
   service list, hostname, optional `wire` profile).

## Add a protocol

1. Copy `components/mp_ssh_banner/` as the template.
2. Define a behaviour struct in the component's own header; the brand fills
   it in. Never name a vendor in `mp_core` or the service.
3. Interpret the brand data, drive the session over an `mp_conn_t`
   (`mp_conn_recv`/`mp_conn_send`), and emit events with
   `mp_evt_begin/str/int/bool/send`.
4. Register legacy compatibility in `main/micropot_main.c` with
   `mp_registry_register(mp_xxx_get_ops(), mp_bind_any(PORT))`, then expose
   identity-independent releases with `mp_registry_register_release()`.
5. Text protocols should build on `mp_linekit`; UDP protocols on
   `mp_udp_listener` (pseudo-sessions included).

No `mp_core`/`mp_brand.h` edits are required.

## Add a service version

Reuse a protocol engine when the release differs only in data-driven exposed
behaviour. Add an immutable behaviour blob to the behaviour-data owner and a
`mp_service_release_t` registration with the same stable `id` and a new
`version`. Set `.behavior` when it is not the owner's default `ops->name`
entry. Register the reference version first; an `implementation` spec without
`@version` resolves to the first registered release.

Set `multi_instance` only after auditing all module-global state. Listener
configuration is boot-lifetime: there is no generic unlisten/drain path, so
changes remain reboot-applied. A version profile must not claim upstream
protocol or vulnerability fidelity that the shared engine does not implement;
add engine-level behaviour and regression tests when those differences matter.

## Add a persona / virtual IP

Add the persona to `s_personas` in `components/mp_core/mp_persona.c` with its
brand id, service list, hostname and optional wire profile. Also assign a
short unique `cfg_ns` (NVS keys are limited to 15 characters) and the service
retained by `minimal_service`. Select it as the primary with Kconfig or the
runtime `persona` key. For an alias, assign its id to a `vdev1..7.persona` key
and configure the matching `.ip`; aliases require a packet-engine wire profile
and a reboot.

Services carry `mp_bind_t {vaddr, port}` and the registry creates the required
per-IP instances. See [`PERSONAS.md`](PERSONAS.md) for runtime behaviour and
current alias limitations.

## Add a wire profile

Define the parameter block and `mp_wprof_t` next to the packet engine (see
`mp_wprof_linux419`), register the profile in `register_all()` and reference
its id from a persona or a scoped `<ns>.wire` override. Keep the wire profile
independent of brand data. stack419 resolves parameters per persona and keeps
ISN/IP-ID state per virtual device, so a new parameter preset does not require
service or brand changes. If the target needs different TCP semantics rather
than different values, implement and validate those semantics explicitly;
do not claim a new OS fingerprint from parameter changes alone.

## Add a configuration key

Register an `mp_cfg_key_t` in the component that owns the setting. Validation,
NVS persistence, audit events, control-channel access and serial CLI access
come from `mp_cfg`. Use `mp_cfg_parse()` for text input instead of ad-hoc
`strtoul` conversions. Fill the scope/group/description/range/options and
advanced/dangerous metadata so `schema` clients can render the setting. Mark
keys `needs_reboot` when listeners or network state cannot be rebuilt safely
in place, and supply an `on_change` hook for live settings. Persona-scoped
keys use `mp_persona_cfg_key()` and the helpers in `mp_persona_cfg.h`.

## Conventions

- Formatting: `.clang-format` (Linux braces, 4-space indent, 80 columns).
- Component names describe role, not vendor software: `mp_http_ui` (vendor
  management pages), `mp_apache` (Apache-style daemon), `mp_ssh_banner`
  (banner harvester), `mp_ssh_server` (real SSH transport).
- Event `proto`/service names are part of the wire schema: keep them stable
  when renaming components, and update `docs/` plus the README when the
  schema changes.
