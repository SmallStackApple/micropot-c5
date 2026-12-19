# Testing and regression

Host tests, firmware builds and hardware checks cover different risks. A
passing host suite does not validate WiFi, wire fingerprints, flash layout or
concurrent on-device memory use.

## PC tool regression tests

The standard-library Python suite checks combined/per-device journaling,
multi-device source attribution, refusal to guess ambiguous ownership,
performance-history ordering and registry persistence. It runs natively on
Windows, Linux and macOS without hardware or third-party packages:

```sh
python -m unittest discover -s test/pc -v
```

On Windows use `python -m unittest discover -s test\pc -v`.

## Host unit tests

The host suite compiles pure component sources directly with ESP/lwIP stubs.
It currently covers configuration and strict parsing, persona presets and
fingerprint overrides, credential hashing, event building, HTTP form parsing,
line editing (including echo/IAC), stack419 packet helpers, the bounded
serial log queue and serial prompt rendering/editing. The serial editor
test includes the production editor with simulated input, time and terminal
output; it checks 20/40/80-column wrapping, asynchronous logs, cursor edits,
CRLF, history drafts, overlong lines, hints and plain mode.

```sh
make -C test/host
```

A successful run ends with `ALL HOST TESTS PASSED`. Remove host binaries with:

```sh
make -C test/host clean
```

The tests require GCC, GNU make, POSIX sockets and OpenSSL. On Debian/Ubuntu:

```sh
sudo apt install build-essential libssl-dev make
```

Native Windows is not supported for the complete suite. To avoid running a
WSL2 VM, use the local ESP-IDF Docker image instead:

```powershell
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 make -C test/host
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 make -C test/host clean
```

WSL2 remains an alternative; see
[`BUILD-WINDOWS.md`](BUILD-WINDOWS.md#6-host-unit-tests-docker-or-wsl2) for setup.

The two serial console tests can also run independently:

```sh
make -C test/host test_console_buffer test_console_editor
./test/host/test_console_buffer
./test/host/test_console_editor
```

On native Windows, use a Visual Studio x64 Native Tools command prompt and
LLVM's host Clang (the Espressif Clang build targets embedded CPUs). From
the repository root, with `build` present:

```bat
clang -std=c11 -Itest/host/stubs -Icomponents/mp_console_io/include test/host/test_console_buffer.c components/mp_console_io/mp_console_buffer.c -o build/test_console_buffer.exe
clang -std=c11 -Wno-deprecated-declarations -Itest/host/console_stubs/windows -Itest/host/console_stubs -Itest/host/stubs -Icomponents/mp_console_io/include test/host/test_console_editor.c components/mp_console_io/mp_console_buffer.c -o build/test_console_editor.exe
build\test_console_buffer.exe
build\test_console_editor.exe
```

## Python tools

The collector and CLI use the Python 3 standard library. The web backend
uses FastAPI/Uvicorn; its offline API tests also use HTTPX. Install the pinned
test dependencies and run the PC regression suite without device access:

```sh
python3 -m pip install -r tools/requirements-web-dev.txt
python3 -m unittest discover -s test/pc -v
```

The suite covers device journal isolation, environment PSK references,
collector startup/shutdown, independent polling, unified stream authentication,
TCP split/coalesced framing, response/event demultiplexing, reconnect and
per-device stream attribution, authenticated APIs,
command validation, bounded request bodies, log cursors/partial lines,
JSONL/CSV exports and SPA routes. A separate syntax check is available:

```sh
python3 -m compileall -q tools
```

On Windows use `python` instead of `python3`. Loopback tests exercise the PC
protocol; signed control-channel, ring replay and collector behaviour on real
firmware still need hardware integration testing.

## React operations console

Node.js 22+ and npm are required only to develop or rebuild the frontend:

```sh
npm --prefix web ci
npm --prefix web test -- --reporter=dot
npm --prefix web run build
```

Vitest exercises registration across background refresh, partial configuration
save failure, device removal confirmation, access-token authentication and log
filter/detail workflows. The build also checks TypeScript. For local development,
run the Python service on port 8080 and `npm --prefix web run dev`; Vite proxies
`/api` to that service. Production serves `web/dist` directly through FastAPI.

For visual review with synthetic device data and temporary journals:

```sh
python3 test/pc/serve_web_review.py
```

Open `http://127.0.0.1:8086/`. This fixture never loads the real registry or
device PSKs. Check overview, running centre, logs, slot configuration, system
settings and dialogs at 1440, 1024, 820, 768, 390 and 320 pixels. Verify Tab,
Shift-Tab, Escape, mobile navigation, visible focus and reduced motion. Tables
may scroll inside their panel; the document must not scroll sideways. These
checks do not prove hardware configuration writes or firmware load behaviour.

## Firmware build

Use the locked ESP-IDF v6.1 environment:

```sh
idf.py set-target esp32c5     # first time only
idf.py build
idf.py size
```

The build also verifies that the pinned wolfSSL/wolfSSH sources still match
the patch anchors. Run `idf.py size` after changing buffers, task stacks or
memory policy and compare the result with [`MEMORY.md`](MEMORY.md).

On Windows, a separate Docker build directory avoids reusing the native
CMake cache:

```powershell
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 idf.py -B build-docker build
docker run --rm -v "${PWD}:/work" -w /work espressif/idf:v6.1 idf.py -B build-docker size
```

## Serial console hardware validation

Use IDF Monitor, PuTTY and a VS Code serial terminal on the device:

1. Verify startup logs precede the prompt, ANSI auto detection and forced
   `terminal ansi`/`terminal plain` modes.
2. At 20, 40 and 80 columns, type across an exact wrap boundary. Move the
   cursor into the middle, inject logs and confirm the input and insertion
   position survive. Resize and press Ctrl-L before repeating.
3. Enable `log.console`, generate event load and check local overflow notices
   without corrupting edits or changing collector delivery. Verify
   `quiet on`/`quiet off` affect local display only.
4. Test Tab candidates, Up/Down draft restoration, Ctrl-C, Home/End/Delete,
   long pastes and independent CR, LF and CRLF submission settings. Confirm
   overlong input never executes a truncated command.
5. In plain mode, confirm logs are deferred until Enter/Ctrl-C and the
   terminal receives no ANSI redraw sequences. Check secret-valued `set`
   commands are absent from history.

Host tests do not validate terminal compatibility, UART/USB timing, task
stack headroom or on-device behaviour under sustained logging. Record
these hardware results separately.

## Unified management/event channel

1. Flash the new firmware, register `proto=stream`, and start the web service
   with `--no-collector`. Confirm management reads work, `log_unified=1`, and
   `log_stream=1` without a listener on port 9999.
2. Send `log.test` while status polling and a paged schema read are active.
   Confirm each response matches its request and only the event enters both the
   combined journal and that device's journal.
3. Stop the web service, generate events, then restart it. Confirm the new
   `log.stream` event appears and offline events return with `replay:true`.
4. Try a wrong PSK and confirm the subscription fails without writing events.
   With two registered nodes, confirm events follow their connections rather
   than `event_host` or event-controlled `sip` fields.
5. Set `log.unified=false` and verify subscription fails explicitly. Configure
   legacy log targets and confirm old UDP/TCP management and collection still
   work, then restore `log.unified=true` for the unified tests.

## W5500 and dual-interface validation

Build at least the WiFi-only and combined WiFi+W5500 configurations. On an
isolated bench LAN, verify:

1. W5500-only DHCP and static IP, then unplug/reconnect Ethernet and confirm
   link recovery and a fresh lease when required.
2. Ping plus Telnet, HTTP, FTP (including PASV retrieval), SSH and collector
   traffic through W5500. Check the advertised MAC with ARP and a dynamic
   `ifconfig` command.
3. `default` scope with each interface selected in turn: the other interface
   may have an IP but must not accept primary-persona service connections.
4. `both` scope: run the same service and `nmap -O` checks against both
   physical IPs. Responses must use the ingress interface and its source MAC.
5. Virtual and management aliases on the default interface only, including
   after selecting W5500 as that interface.
6. Serial `status`, secondary `net.up` events, duplicate static-IP rejection,
   per-interface MAC overrides and cable/WiFi loss without stale IP state.

The GPIO defaults are examples; record the actual SPI wiring and clock with
hardware results. Host tests cannot validate W5500 SPI, link recovery, netif
binding or source-interface selection.

## Device slots and service releases

1. Upgrade a device with existing `persona`, `vdevN.*` and canonical provider
   overrides. Before adding `sN` values, confirm the listener set and golden
   behaviour are unchanged.
2. In the Web UI, stage a disabled custom persona and bind it to a virtual slot
   in the same reboot cycle. Verify duplicate alias, management-address and
   empty-persona rejection before saving.
3. Configure two Apache releases on two ports of one persona, plus OpenSSH
   7.9p1 and 8.4p1 on two other ports. Reboot and verify each listener uses its
   own pages, headers, SSH protocol identifier and host-key context.
4. Run `services` and page through `instances`; confirm repeated kinds and all
   non-empty slots are represented. Confirm `personas.services` retains its
   legacy object shape for older clients.
5. Check duplicate `(vaddr, port)` rejection, the 24-instance ceiling, FTP PASV
   on repeated control listeners, and explicit rejection of a second
   single-instance `mp_http_ui` provider.

## Golden event-stream regression

This check needs hardware. Capture equivalent interactions with old and new
firmware, then compare their event streams:

```sh
python3 tools/log_collector.py --out logs/baseline &     # old firmware
python3 tools/mock_client.py --host <ip> --persona camera --mode all

python3 tools/log_collector.py --out logs/candidate &    # new firmware
python3 tools/mock_client.py --host <ip> --persona camera --mode all

python3 tools/golden_check.py logs/baseline/micropot-*.jsonl \
                              logs/candidate/micropot-*.jsonl --ignore sid
```

Run the collectors and attackers in separate terminals as appropriate. Keep
network conditions and persona configuration consistent between captures.

## Real-tool persona validation

Run these checks only against your own isolated lab device:

```sh
ip=<device-ip>
nmap -O --osscan-guess $ip
nmap -sV -p21,22,23,80 $ip
nmap --script ssh2-enum-algos -p22 $ip
ssh root@$ip
hydra -l root -P wordlist.txt ssh://$ip
lftp -u root,toor $ip -e "ls /etc; get /etc/passwd; bye"
curl -i http://$ip/nonexistent
```

For `linux-419`, expect Linux 4.19-oriented OS guesses and service identities
including vsftpd 3.0.3, OpenSSH 7.9p1 and Apache 2.4.38. The example Linux
persona credential is `root` / `toor`; confirm current brand data when using
custom credentials.

`tools/fingerprint_check.sh` wraps fingerprint checks and requires nmap. OS
detection may require elevated privileges (and Npcap on Windows).

### Persona and independent fingerprint validation

1. With no scoped overrides, capture the existing Linux 4.19 golden traffic
   and confirm the default fingerprint is unchanged.
2. Assign two aliases different personas or different `<ns>.fp.*` overrides.
   Reboot, then run `nmap -O` and direct SYN/closed-RST/ICMP/UDP probes against
   both addresses. Confirm the selected TTL, DF, MSS, window and options differ
   as configured.
3. Establish and retransmit sessions on both aliases, including FTP PASV.
   Verify every response uses the destination alias's profile, not the profile
   of the first initialized listener.
4. Compare ISN and ICMP IP-ID sequences across aliases for unintended shared
   counters. A shared MAC is expected; shared fingerprint state is not.
5. Exercise `recommended`, `minimal` and `full`, explicit service/port
   overrides, unsupported services and same-address port conflicts. Check
   `personas`, serial logs and actual open ports after reboot.
6. Confirm scoped credentials regenerate Linux `/etc/shadow` consistently,
   remain redacted in management replies, and do not alter another persona.

### Custom profile and cross-brand service validation

1. Stage an enabled `u1` profile using all four service kinds, with at least
   two providers different from the base brand.
2. Confirm `schema u1.` shows provider, port, identity, network and
   fingerprint keys before and after `u1.enable` is set.
3. Apply a disabled profile to `vdev1.persona`; it must be rejected. Enable
   it, reboot, and verify the alias starts.
4. Exercise every configured protocol and confirm the implementation
   identity (greeting, banner, Server header) matches its provider, not the
   base brand.
5. Set `u1.net=wifi`, `eth` and `both` in turn. Verify no honeypot listener or
   stack419 reply appears on an unselected physical primary address while the
   management plane remains reachable on its configured default interface.
6. Set `u1.wmac`/`u1.emac`, then verify global `net.wifi_mac`/`net.eth_mac`
   precedence, duplicate-MAC rejection and ARP source MACs on both NICs.
7. Test duplicate ports, an unknown provider, a provider lacking the requested
   behaviour, a disabled interface, and more active instances than the global
   budgets. Each must produce an actionable configuration/boot error.
8. Compare one custom composite against direct probes with `nmap -sV`, SSH,
   HTTP, FTP and Telnet clients, then repeat with an alias vdev to check
   per-vdev fingerprint context.

Vendor `mp_http_ui` responses remain on lwIP and must be reported separately
from stack419 fingerprint results.

## Load and resource checks

After memory, listener or stack changes, repeat representative concurrent
connections, SSH pre-authentication floods and connection-churn tests. Watch:

- `svc.overload`, `log.dropped` and `session.reaped` events
- `system.perf` / management `status` heap, PSRAM, TCB and session watermarks
- `heap_largest` under repeated SSH KEX, `syn_dropped`/`retransmits` during
  connection floods, `s419_tx_errors`, collector send failures and CPU%
- unexpected task-watchdog resets or collector-induced stalls; inspect
  `micropotctl.py ... tasks` runtime and stack watermarks after the run

For alert verification, temporarily set `perf.int_ms=5000`, then raise
`perf.heap_kb`/`perf.psram_kb` above the corresponding minimum watermark and
lower `perf.temp_warn_c` below the current temperature. Each should emit one
`system.alert` edge; restoring a normal threshold re-arms the temperature
alert, while the PSRAM minimum-watermark alert remains latched. Drive TCBs
to at least 15/16 of `stack.tcbs` for `tcb_near_cap`.
Restore all thresholds afterwards. Confirm the serial `stats:` line, management
`status`, collector JSON and web history carry the same new values without a
truncated `system.perf` data object.

Leave console event echo and periodic link probes disabled during load tests.
Record firmware configuration with results because session, ring, TCB and
pre-authentication limits materially change capacity.

## Documentation-only changes

For documentation-only work, check relative links, referenced commands and
`git diff --check`. Run host/Python checks when available, but do not claim
that they prove unchanged firmware behaviour; hardware validation remains a
separate step.
