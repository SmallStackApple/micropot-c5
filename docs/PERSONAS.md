# Personas and virtual devices

A persona combines a brand, a service list and a hostname. A wire profile is
an independent axis describing L3/L4 behaviour. Virtual devices bind these
choices to IPv4 addresses.

## Persona overlays and fingerprint contexts

The four built-in personas are preset templates for the same independent
profile model used by custom slots `u1`..`u4`. `recommended` uses the static,
brand-coherent definition documented here; `minimal` exposes only the primary
application service, while `full` enables all services supported by that
brand. Per-persona NVS overrides can then change individual services, ports,
identity strings, credentials and supported wire parameters. A custom profile
selects each canonical service kind (Telnet, HTTP, SSH, FTP) independently
from the cross-brand service catalogue, so one device can combine, for
example, Hikvision Telnet with Apache HTTP, OpenSSH and vsFTPd. The overrides
require a reboot and never mutate shared brand behaviour tables. See
[`OPERATIONS.md`](OPERATIONS.md#custom-personas-and-cross-brand-services) for
namespaces, provider syntax, commands and precedence.

A profile also selects its primary exposure (`wifi`, `eth`, or `both`) and can
provide per-interface MAC defaults. MACs remain physical-interface properties:
all vdev aliases on one NIC share that NIC's MAC, and the management plane
stays on the configured default interface. Explicit global `net.*` settings
take precedence over profile defaults.

For stack419 traffic, the selected wire profile supplies a per-persona
parameter block. Each virtual device also owns separate ISN and ICMP IP-ID
runtime state. Listeners, established TCBs, retransmissions, closed-port RST,
ICMP and UDP replies resolve this context from the actual destination address;
this includes the shared FTP PASV listener pool. Resource ceilings such as
TCB count and ring capacity remain global.

Only `linux419` is currently a validated fingerprint profile. Adding a new
profile requires reference fingerprint data and packet/golden regression, not
merely changing a few Linux 4.19 values. Vendor HTTP served by
`esp_http_server` remains on lwIP and is not covered by stack419 fingerprint
overrides.

## Multiple virtual devices

The default interface supports a primary IPv4 address, up to seven persona
aliases and a dedicated management address. All aliases share the default
interface MAC. This matches IP aliasing on a real host and also respects the
single-MAC constraint of an 802.11 infrastructure station. When WiFi and
W5500 run concurrently, each physical interface has its own primary IP/MAC;
aliases still belong only to the selected default interface.

`mp_vif` answers ARP for aliases and diverts alias-destined IPv4 traffic into
the packet engine through esp-lwip's `LWIP_HOOK_IP4_INPUT` before lwIP drops
it as not-for-us. Listeners match `(vaddr, port)`; the wildcard binding serves
the primary address.

Configure aliases with the build-time *Virtual devices (IP aliases)* menu or
runtime `vdev1..7.ip` and `vdev1..7.persona` keys. Alias changes require a
reboot. Keep aliases outside the DHCP pool so the primary lease cannot
collide with an alias.

Persona identity (brand/hostname/credentials), service releases and wire
profile (L3/L4 behaviour) are independent. The Web UI's slot editor composes
them without making the device brand choose the service implementation. Each
persona retains its four legacy canonical service bindings and adds `s1..s4`
for identity-independent `implementation[@version]` instances. Multiple HTTP,
SSH, Telnet or FTP instances may therefore use different ports, subject to the
24-instance/listener budgets and provider capabilities.

Built-in personas are reference configurations. Release ids include `apache`
(2.4.38 and 2.4.49), `openssh` (7.9p1 and 8.4p1), `dropbear` (2012.55 and
2014.63) and `vsftpd` (3.0.3). These are behaviour profiles for the existing
protocol engines, not complete emulations of every upstream release difference.
Mixing brand vendors on one MAC is allowed but emits a narrative-coherence
warning at boot because the network sees one multi-identity host.

## L2 identity: MAC and DHCP hostname

Each brand declares a vendor OUI in `mp_brand_meta_t.mac_oui`. At boot,
`mp_net_init()` combines that OUI with the unique tail of each interface's
factory eFuse MAC, keeping boards and physical interfaces distinct. WiFi uses
`esp_wifi_set_mac()` while disabled; W5500 receives `ETH_CMD_S_MAC_ADDR`
before the Ethernet driver starts. The DHCP hostname comes from
`mp_persona_t.hostname`.

`net.mac` overrides the complete default-interface address
(`aa:bb:cc:dd:ee:ff`), while `net.wifi_mac` and `net.eth_mac` provide explicit
per-interface overrides. `net.hostname` overrides the DHCP hostname. All
require a reboot. The first MAC octet must have bit 0 clear (an even first
octet), and two concurrently enabled interfaces must not share a MAC.

| Brand | Vendor OUI | Nmap prefix lookup | Hostname |
|---|---|---|---|
| `hikvision_ipcam` | `44:19:B6` | Hangzhou Hikvision | `IPCAM-01` |
| `tplink_router` | `00:1D:0F` | TP-Link Technologies | `TP-LINK_WR841N` |
| `hp_printer` | `00:01:E6` | Hewlett Packard | `HP-LaserJet-M428` |
| `linux_419` | `00:E0:4C` | Realtek | `linux` |

Other OUIs can be assigned in brand data for a deliberate lab scenario. Use
identity spoofing only on networks you own.

## Brand-coherent service behaviour

- **Telnet echo:** the server negotiates WILL ECHO and echoes input BusyBox
  style: usernames and shell commands are visible, passwords are not.
- **Reboot commands:** `reboot` and `shutdown` return the brand's canned
  response, linger briefly and drop the session with `reason:"reboot"`.
- **Consistent identity:** the spoofed station MAC and the MAC returned by
  shell `ifconfig` agree.
- **HTTP identity:** the `Server` header and error-page address line come
  from the active brand.
- **Flood safety:** listeners share a session budget. Excess connections are
  accepted and closed immediately with `svc.overload`; logging does not emit
  per-packet UART messages from the tcpip thread.

## Linux 4.19 simulation persona

The `linux-419` persona selects brand `linux_419`, hostname `linux` and the
`linux419` wire profile. Select it under *Device persona* → *Generic Linux
4.19 server*, or assign it to a virtual-device alias.

### TCP/IP wire behaviour

`mp_stack419` uses lwIP raw PCBs to intercept inbound TCP, UDP and ICMP before
lwIP's own stack. Replies are built complete, including the IP header, and
emitted through an IP_HDRINCL PCB. Behaviour is modelled on Linux v4.19
sources:

- ISN generation follows `secure_tcp_sequence_number` using SipHash-2-4 over
  the four-tuple and a 64 ns clock.
- SYN-ACK options follow `tcp_options_write` (`MSS|NNS|NW`, nmap
  `M5B4NNSNW6`).
- LISTEN probes and closed-port resets follow `tcp_rcv_state_process` and
  `tcp_v4_send_reset` (nmap T2–T7 behaviour).
- ICMP echo and port-unreachable responses follow `icmp.c` (IE/U1).
- The target is the generic `Fingerprint Linux 4.19` nmap-os-db record:
  timestamps disabled (`TS=U`), TCP IP-ID 0, window 64240 (`FAF0`), TTL 64
  and DF set.

A small TCP session machine provides handshake, sequence/ack tracking,
delayed ACK, retransmission, FIN/RST and TIME_WAIT. Services run unchanged on
the `s419` transport backend. lwIP still handles ARP and the honeypot's own
outbound collector traffic.

### Application services

- **Telnet:** a bash-flavoured shell over the fake filesystem, with real cwd,
  `ls/cd/cat/grep`, live `ifconfig/ip/route`, canned `ps/df/free/ss/netstat`,
  and `wget/curl` URL harvesting as `telnet.download` events.
- **HTTP:** Apache/2.4.38-style responses, default *It works!* index, error
  documents and `<address>` signatures, keep-alive, 400 for missing Host and
  405 for POST/TRACE to static content.
- **SSH:** real SSH-2.0 through wolfSSH, `SSH-2.0-OpenSSH_7.9p1`, stable
  RSA-2048 and ECDSA P-256 host keys, password capture and an encrypted shell
  for valid credentials. Events include `ssh.auth_attempt` and `ssh.command`.
- **FTP:** vsftpd 3.0.3-style greetings and command responses, read-only
  RETR/LIST and PASV data channels. Events include `ftp.login_attempt` and
  `ftp.download`; excess clients receive 421 rather than reproducing a crash.

### Fake filesystem

`linux419_fs.c` supplies a distro-neutral tree including `/etc/passwd`,
`/etc/shadow`, `/etc/ssh/sshd_config`, `/proc/*`, `/var/log/auth.log` and
`/root/.bash_history`. The reserved `storage` partition remains available
for the planned writable overlay behind `mpfs_overlay_*`.

## Current limitations

- All virtual devices share one MAC. Mixed vendors are warned about but not
  forbidden.
- Alias devices require a packet-engine wire profile such as stack419.
  lwIP-socket services, including vendor `mp_http_ui` pages, serve only the
  primary address. The FTP PASV pool is shared and wildcard-bound.
- Remote changes marked `needs_reboot` require a restart; listeners are not
  torn down and rebound live.
- Persona time is a fixed base plus uptime, so the emulated host appears to
  have a drifting RTC.
- The fake filesystem is read-only. Shell and FTP uploads are simulated.
  Its contents are a provider-global template: multiple personas sharing the
  Linux provider share hostnames, files and the generated `/etc/shadow`
  template, although authentication and event attribution remain persona
  scoped.
- Each real `sshd` instance owns its wolfSSH context, host-key selection and
  protocol banner. KEX serialization, pre-auth limits, the FTP PASV pool and
  the fake filesystem remain shared resources rather than fully isolated
  per-service sandboxes.
- FTP PASV uses a fixed four-port pool (40021–40024), not kernel ephemeral
  ports.
- UDP collector transport cannot detect a silently dead collector; see
  [`OPERATIONS.md`](OPERATIONS.md#logging-reliability).

For real-tool validation commands see [`TESTING.md`](TESTING.md).
