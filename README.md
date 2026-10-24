# MicroPot-C5

MicroPot-C5 is a resource-constrained, multi-virtual-device honeypot for the
ESP32-C5 (module N16R8: 16 MB flash + 8 MB PSRAM). It presents brand-coherent
network services on one primary IPv4 address and optional virtual-device
aliases, while streaming structured JSON events to a PC collector.

> **Use only on your own isolated lab network.** The firmware spoofs device
> identities, serves fake login pages and captures submitted credentials.

## Features

- HIKVISION camera, TP-LINK router, HP printer and generic Linux 4.19 personas
- Telnet, HTTP, FTP, banner-only SSH and real SSH-2.0 services
- Up to eight virtual IPv4 devices on one station MAC
- Independent persona and TCP/IP wire-profile selection per virtual device
- Runtime configuration through NVS, a signed control channel or serial CLI
- UDP/TCP JSONL event collection and a multi-device management web UI
- Host unit tests and hardware-oriented fingerprint/golden regression tools

## Documentation

- [`docs/OPERATIONS.md`](docs/OPERATIONS.md) — run, configure, collect events and manage devices
- [`docs/PERSONAS.md`](docs/PERSONAS.md) — brands, virtual devices and Linux 4.19 behaviour
- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — component layering, transport and event model
- [`docs/MEMORY.md`](docs/MEMORY.md) — SRAM/PSRAM/flash budgets and allocation policy
- [`docs/TESTING.md`](docs/TESTING.md) — host tests, golden regression and hardware validation
- [`docs/EXTENDING.md`](docs/EXTENDING.md) — add a brand, protocol, persona or wire profile
- [`docs/BUILD-WINDOWS.md`](docs/BUILD-WINDOWS.md) — native Windows build, flash and WSL2 tests
- [`docs/ROADMAP.md`](docs/ROADMAP.md) — completed baseline and remaining work

## Architecture

```
 brands / personas             protocol services
+-------------------+         +---------------------------+
| mp_brand_*        |-------->| telnet / HTTP / FTP / SSH |
| behaviour tables  |         | brand-agnostic interpreters |
+-------------------+         +-------------+-------------+
                                            |
                                  +---------v----------+
                                  | mp_core / mp_xport |
                                  | registry + budgets |
                                  +---------+----------+
                                            |
                               +------------+------------+
                               |                         |
                         lwIP sockets             stack419 engine
                               |                         |
                               +------------+------------+
                                            |
                                      ESP32-C5 WiFi

 services --> mp_log event bus --UDP/TCP--> tools/log_collector.py
```

Most protocol services run on `mp_xport` and contain no vendor response data;
the primary-only `mp_http_ui` server is the documented transport exception.
Brands publish open, protocol-keyed behaviour tables and the event bus remains
protocol-agnostic. See [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) for the
component inventory and invariants.

## Prerequisites

- ESP-IDF **v6.1** (locked)
- Python 3.10+ for PC-side tools; the scripts use only the standard library
- An ESP32-C5 N16R8 board for firmware and hardware validation

On the original Linux development machine, ESP-IDF is activated with:

```sh
source /home/xiaoboluo/.espressif/tools/activate_idf_v6.1.sh
```

On Windows, use the ESP-IDF 6.1 PowerShell environment and follow
[`docs/BUILD-WINDOWS.md`](docs/BUILD-WINDOWS.md).

## Build and flash

```sh
idf.py set-target esp32c5     # first time only
idf.py build
idf.py menuconfig
idf.py -p /dev/ttyACM0 flash monitor
```

Set at least the WiFi credentials, collector address and primary persona under
*MicroPot-C5 honeypot*. On Windows, replace the serial device with the board's
COM port, for example `idf.py -p COM5 flash monitor`.

`idf.py build` downloads the pinned wolfSSL/wolfSSH components and applies the
registry patches through `tools/patch_wolfssl.cmake`. If
`managed_components/` is deleted, run `idf.py reconfigure`.

## Quick start

1. Start the collector on a PC attached to the same isolated LAN:

   ```sh
   python3 tools/log_collector.py --host 0.0.0.0 --port 9999 --proto both
   ```

   On Windows, use `python` instead of `python3`.

2. Configure and flash the firmware. The serial log reports the primary IP:

   ```text
   honeypot online at 192.168.1.100
   ```

3. Generate a basic interaction:

   ```sh
   python3 tools/mock_client.py --host 192.168.1.100 --persona camera --mode all
   ```

4. Watch JSONL events under `logs/micropot-YYYYMMDD.jsonl`.

Runtime configuration, virtual-device aliases and the management web UI are
covered in [`docs/OPERATIONS.md`](docs/OPERATIONS.md). Service behaviour and
real-tool examples are in [`docs/PERSONAS.md`](docs/PERSONAS.md) and
[`docs/TESTING.md`](docs/TESTING.md).

## Test

```sh
make -C test/host
```

The host tests use POSIX sockets and OpenSSL. Run them in WSL2 on Windows.
They do not replace on-device build, fingerprint, load or golden regression
checks; see [`docs/TESTING.md`](docs/TESTING.md).

## Repository layout

| Path | Contents |
|---|---|
| `components/` | Core services, protocol interpreters and support modules |
| `components/brands/` | Brand behaviour tables, web pages, fake files and host keys |
| `main/` | Boot sequence, Kconfig and component dependencies |
| `tools/` | Collector, management clients, mock attacker and validation helpers |
| `test/host/` | Hardware-independent unit tests |
| `docs/` | Operations, architecture, validation and extension guides |

Generated `build/`, `managed_components/`, local `sdkconfig`, logs and device
secrets are intentionally excluded from version control.
