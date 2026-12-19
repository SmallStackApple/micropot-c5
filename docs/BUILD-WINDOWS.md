# Building MicroPot-C5 on Windows

Native Windows 10/11 x64 is supported for the firmware build, flashing and
the Python PC tools. The host unit tests are POSIX-only; run those in WSL2
(see the bottom of this page).

The build does **not** need Git Bash, `sh`, `sed`, MSYS2 or WSL. wolfSSL is
provided by the pinned `third_party/wolfssl` Git submodule; wolfSSH remains a
managed component and its compatibility patch is applied during configure.

## 1. Prerequisites

- **ESP-IDF 6.1** installed with the Espressif installer. Open the
  *ESP-IDF 6.1 PowerShell* shortcut (or run `export.ps1` in a normal
  PowerShell). The Linux activation script mentioned in the README is not
  used on Windows.
- **Python 3.10+** (the installer's bundled Python is fine).
- **Git for Windows**.
- A USB driver for the board:
  - ESP32-C5 dev boards normally expose **USB-Serial/JTAG**, which
    Windows 10/11 recognises natively as a COM port.
  - If your board uses a separate UART bridge (CP210x, CH343, ...), install
    the vendor driver.

## 2. Use a short, ASCII-only path

wolfSSL has deep source paths and Windows still has a 260-character limit
in many tools. Clone to something like `C:\esp\micropot-c5`, not under a
long `C:\Users\<name>\Documents\...` path, and avoid spaces/non-ASCII.

Enable long paths as a safety net:

```powershell
git config --global core.longpaths true

# Administrator PowerShell:
New-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem `
  -Name LongPathsEnabled -Value 1 -PropertyType DWORD -Force
```

## 3. Build

```powershell
cd C:\esp\micropot-c5
git submodule update --init --recursive

idf.py set-target esp32c5      # first time only
idf.py build
```

wolfSSL is pinned at commit `3dcc8acc7da2b509b3b3bff609fd56bf708ab3d8` and
already includes ESP32-C5 support. The component adapter compiles the upstream
memory diagnostics file as GNU C17 because ESP-IDF 6.1 otherwise treats its
`thread_local` identifier as a C23 keyword.

If you ever delete `managed_components/`, re-run:

```powershell
idf.py reconfigure
```

Do **not** reuse a Linux `build/` directory on Windows. Delete `build/`
when switching hosts. `sdkconfig` can be reused, but it is not committed
because it may contain WiFi credentials and a local collector address.

## 4. Configure and flash

```powershell
idf.py menuconfig
```

Set at least:

- Network interface(s); WiFi SSID / password when WiFi is used
- For W5500: actual SPI/INT/RST GPIOs and DHCP or static IPv4 settings
- *Management plane* → management IPv4 and a non-default control PSK
- *Device persona* (camera / router / printer / Linux 4.19)
- Legacy collection only: set `log.unified=false`, then configure the collector
  IPv4 (`Log host`) and port. The default unified stream needs neither.

Then find the COM port in Device Manager (*Ports (COM & LPT)*) and flash:

```powershell
idf.py -p COM5 flash monitor
```

Notes:

- If flashing cannot connect, hold **BOOT**, tap **RESET**, release BOOT,
  and retry. Close any other serial monitor first.
- `idf.py monitor` exits with `Ctrl+]`.
- The serial console prints the obtained IP, e.g.
  `honeypot online at 192.168.1.100`.
- `CONFIG_MICROPOT_LOG_CONSOLE` is off by default; events go to the
  authenticated management stream, not to the serial console.

## 5. PC-side tools

The collector and CLI use only the standard library. The integrated web
console uses FastAPI and Uvicorn; install its server dependency set,
then build the local React bundle with Node.js 22+. Use `python`, not `python3`:

```powershell
# Integrated web UI + unified management/event streams
copy tools\devices.example.json tools\devices.json
python -m pip install -r tools\requirements-web.txt
npm --prefix web ci
npm --prefix web run build
python tools\micropot_web.py --no-collector
```

Edit `tools\devices.json` first. Keep `"proto":"stream"`; `host` and `port`
then identify the single management/event endpoint and the PSK authenticates
the subscription. No `event_host` is needed, even with multiple nodes. The
combined JSONL remains in `logs\`, and device-isolated copies are written below
`logs\devices\<name>\`.

The old two-process mode is still supported for `log.unified=false` and legacy
`udp`/`tcp` registry entries (for multiple legacy nodes, set `event_host` to
each node's primary/source IP):

```powershell
python tools\log_collector.py --host 0.0.0.0 --port 9999 --proto both
python tools\micropot_web.py --no-collector
```

The web UI binds `127.0.0.1` by default. If you bind it to a LAN address,
`--token` (or `MICROPOT_WEB_TOKEN`) is now **required**; otherwise the
process refuses to start.

Set the PSK for a device through an environment variable if you do not want
it in `devices.json`:

```powershell
$env:MICROPOT_PSK = "your-psk"
$env:MICROPOT_WEB_TOKEN = "your-web-token"
python tools\micropot_web.py --bind 0.0.0.0
```

The log collector's terminal output uses ANSI colours only when the
terminal is known to support them. Use `--no-color` to force plain text.

## 6. Host unit tests (Docker or WSL2)

The sources under `test/host` use `socketpair`, `<unistd.h>`, GNU make and
OpenSSL. They do not build with native Windows toolchains. To avoid the WSL2
VM, use the existing ESP-IDF Docker image:

```powershell
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 make -C test/host
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 make -C test/host clean
```

Alternatively, use WSL2:

```sh
sudo apt update
sudo apt install build-essential libssl-dev make
cd /mnt/c/esp/micropot-c5
make -C test/host
```

MSYS2 can build some of the targets, but `test_linekit` needs
`socketpair()` and may not link. WSL2 is the supported path. Additional
regression and hardware checks are described in
[`TESTING.md`](TESTING.md).

## 7. Shell helpers

Only these helper scripts remain POSIX shell:

- `tools/gen_host_keys.sh` — host keys are committed, so this is only
  needed when regenerating them.
- `tools/fingerprint_check.sh` — needs nmap; `-O` needs Npcap and an
  Administrator shell on Windows.
- `tools/patch_wolfssh.sh` — optional manual wrapper; normal builds run the
  CMake implementation (`tools/patch_wolfssh.cmake`) directly.

Run them from WSL2 or Git Bash. The normal build does not need either shell.

## 8. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| `wolfSSH rsa-sha2-512 patch anchor is missing` | wolfSSH version drift; restore the pinned 1.4.20 version or update `tools/patch_wolfssh.cmake` |
| `wolfSSL submodule is missing` | run `git submodule update --init --recursive` |
| `No such file or directory: .../managed_components/...` | dependencies were deleted; run `idf.py reconfigure` |
| `FileNotFoundError` / path too long | move the project to a short path and enable long paths |
| `could not open port COMx` | another monitor is open, or the wrong COM port is selected |
| no unified events | use `proto=stream`, keep `log.unified=true`, check `status.log_stream` |
| legacy firewall prompt / events never arrive | allow Python on private networks for the legacy collector port (default 9999) |
| `stale ts` from the control plane | two clients sent commands in the same millisecond; update the tools (monotonic ts) or retry |
| raw `\033[...]` in collector output | terminal without VT support; use `--no-color` or Windows Terminal |

## 9. Isolation

Only run this firmware on an isolated lab network. It spoofs vendor OUIs,
serves fake login pages and captures credentials; using it on networks you
do not own is illegal in most jurisdictions.
