# Testing and regression

Host tests, firmware builds and hardware checks cover different risks. A
passing host suite does not validate WiFi, wire fingerprints, flash layout or
concurrent on-device memory use.

## Host unit tests

The host suite compiles pure component sources directly with ESP/lwIP stubs.
It currently covers configuration and strict parsing, persona presets and
fingerprint overrides, credential hashing, event building, HTTP form parsing,
line editing (including echo/IAC) and stack419 packet helpers.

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

## Python tools

The scripts under `tools/` use only the Python 3 standard library. A quick
syntax check can be run without device access:

```sh
python3 -m compileall -q tools
```

On Windows use `python` instead of `python3`. This checks syntax only; signed
control-channel and collector behaviour still need integration testing.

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

Vendor `mp_http_ui` responses remain on lwIP and must be reported separately
from stack419 fingerprint results.

## Load and resource checks

After memory, listener or stack changes, repeat representative concurrent
connections, SSH pre-authentication floods and connection-churn tests. Watch:

- `svc.overload`, `log.dropped` and `session.reaped` events
- `system.perf` / management `status` heap, PSRAM, TCB and session watermarks
- unexpected task-watchdog resets or collector-induced stalls

Leave console event echo and periodic link probes disabled during load tests.
Record firmware configuration with results because session, ring, TCB and
pre-authentication limits materially change capacity.

## Documentation-only changes

For documentation-only work, check relative links, referenced commands and
`git diff --check`. Run host/Python checks when available, but do not claim
that they prove unchanged firmware behaviour; hardware validation remains a
separate step.
