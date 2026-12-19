# MicroPot-C5

MicroPot-C5 is a resource-constrained, multi-virtual-device honeypot for the
ESP32-C5 (module N16R8: 16 MB flash + 8 MB PSRAM). It presents brand-coherent
network services on one primary IPv4 address and optional virtual-device
aliases, while streaming structured JSON events to a PC collector.

> **Use only on your own isolated lab network.** The firmware spoofs device
> identities, serves fake login pages and captures submitted credentials.

## Features

- HIKVISION camera, TP-LINK router, HP printer and generic Linux 4.19 presets
- Four additional independent custom-persona slots (`u1`..`u4`)
- Identity-independent service catalog with versioned Apache, OpenSSH,
  Dropbear, vsftpd and device-specific behaviour profiles
- Multiple instances of the same service kind on independent ports, with
  bounded per-persona slots and global resource limits
- Telnet, HTTP, FTP, banner-only SSH and real SSH-2.0 services
- WiFi station, W5500 SPI Ethernet, or both interfaces concurrently
- Up to eight virtual IPv4 devices on the default interface MAC
- Independent persona and TCP/IP wire-profile selection per virtual device
- Per-interface WiFi/Ethernet MACs plus persona-controlled primary exposure
- Runtime configuration through NVS, a signed control channel or serial CLI
- Per-persona recommended/minimal/full presets, service/identity overrides and
  independently selectable stack419 fingerprint profiles
- One HMAC-authenticated TCP stream per device for management plus JSONL events,
  with legacy UDP/TCP collection and an integrated multi-device operations UI
  with live health, performance history and per-device journals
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
 device slots                  service release catalog
+-------------------+         +---------------------------+
| identity + wire   |         | implementation + version  |
| + service slots   |-------->| telnet / HTTP / FTP / SSH |
+-------------------+         | brand-agnostic engines    |
                              +-------------+-------------+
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
                                      ESP32-C5 WiFi / W5500

 services --> mp_log event bus --authenticated TCP--> micropot_web.py
                              (management replies share the same connection)
 Legacy: mp_log --UDP/TCP--> log_collector.py (log.unified=false)
```

Most protocol services run on `mp_xport` and contain no vendor response data;
the primary-only `mp_http_ui` server is the documented transport exception.
Brands publish open, protocol-keyed behaviour tables and the event bus remains
protocol-agnostic. See [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) for the
component inventory and invariants.

## Prerequisites

- ESP-IDF **v6.1** (locked)
- Python 3.10+ for PC-side tools. The collector and CLI use only the standard
  library; the integrated web console also requires FastAPI and Uvicorn from
  [`tools/requirements-web.txt`](tools/requirements-web.txt).
- Node.js 22+ and npm for rebuilding the local React operations console under
  `web/`.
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

Set at least the network interface, WiFi credentials when used, management
address/PSK and primary persona under *MicroPot-C5 honeypot*. A separate
collector address is needed only for legacy `log.unified=false` mode. On
Windows, replace the serial device with the board's
COM port, for example `idf.py -p COM5 flash monitor`.

wolfSSL is pinned as a Git submodule at `third_party/wolfssl`; wolfSSH remains
an ESP-IDF managed component. After cloning, initialize the submodule with
`git submodule update --init --recursive`, then run `idf.py build`. The CMake
configure step applies `tools/patch_wolfssh.cmake`. If `managed_components/`
is deleted, run `idf.py reconfigure`.

## Network interfaces and W5500

The default build remains WiFi-only. Under *MicroPot-C5 honeypot → Network*:

- Enable **W5500 SPI Ethernet support** and select the **default interface**.
- For W5500-only operation, disable WiFi support. For concurrent operation,
  compile both interfaces and optionally enable **Expose the primary persona
  on both physical interfaces**.
- WiFi and W5500 have independent DHCP/static-IP settings. Two physical
  interfaces must never have the same IP or MAC address.
- Virtual-device and management aliases stay on the default interface.

W5500 pins are Kconfig values, not board assumptions. The initial values are
only example wiring for ESP32-C5: SPI host `1` (`SPI2_HOST`), SCLK `6`, MISO
`5`, MOSI `7`, CS `4`, INT `3`, RST `2`, at 20 MHz. Change them to match the
actual board. Set INT or RST to `-1` when unconnected; INT `-1` enables
polling. Use 3.3 V logic and a common ground, and follow the module's own power
requirements.

Runtime keys `net.wifi_on`, `net.eth_on`, `net.default` (`wifi`/`w5500`) and
`net.scope` (`default`/`both`) take effect after reboot and can only enable
support compiled into the firmware. `net.wifi_mac` and `net.eth_mac` override
individual MACs; legacy `net.mac` applies to the default interface only.
See [`docs/OPERATIONS.md`](docs/OPERATIONS.md#network-interfaces).

The W5500 driver is the pinned official `espressif/w5500` component (2.0.0),
required by ESP-IDF 6.1 rather than built into `esp_eth` itself.

## Quick start

1. Start the integrated operations console on a PC attached to the same
   isolated LAN (edit the device addresses and PSKs first). The example registry
   uses `proto=stream`, so management and logs share each device's control port:

   ```sh
    cp tools/devices.example.json tools/devices.json
    python3 -m pip install -r tools/requirements-web.txt
    npm --prefix web ci
    npm --prefix web run build
    python3 tools/micropot_web.py --no-collector
   ```

   On Windows, use `copy` and `python`. This starts the web UI on
   `127.0.0.1:8080`; `--no-collector` suppresses the unused legacy port-9999
   listener but retains unified JSONL journaling. Device status refreshes every
   2 seconds by default; use the top-bar selector for 1, 2, 5 or 10 seconds. The
   startup default can be set with `--poll-interval 5` or `MICROPOT_POLL_INTERVAL`.
   Old firmware always uses the legacy collector. For capture-only use with new
   firmware, set `log.unified=false` and run
   `python3 tools/log_collector.py --host 0.0.0.0 --port 9999 --proto both`.

2. Configure and flash the firmware. The serial log reports the primary IP:

   ```text
   honeypot online at 192.168.1.100
   ```

3. Generate a basic interaction:

   ```sh
   python3 tools/mock_client.py --host 192.168.1.100 --persona camera --mode all
   ```

4. Watch current health, trends and recent events in the web UI's running
   centre. Raw JSONL is under `logs/micropot-YYYYMMDD.jsonl`, with
   device-isolated copies under `logs/devices/<name>/`.

Runtime configuration, virtual-device aliases and the management web UI are
covered in [`docs/OPERATIONS.md`](docs/OPERATIONS.md). Service behaviour and
real-tool examples are in [`docs/PERSONAS.md`](docs/PERSONAS.md) and
[`docs/TESTING.md`](docs/TESTING.md).

## Test

```sh
python -m unittest discover -s test/pc -v  # native PC tool tests
make -C test/host                         # pure firmware component tests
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
