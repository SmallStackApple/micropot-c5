#pragma once

#include "esp_err.h"
#include "mp_persona.h"
#include "mp_s419_params.h"
#include "mp_wprof.h"
#include "mp_xport.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * mp_stack419 — Linux 4.19 TCP/IP behaviour engine
 *
 * Intercepts inbound TCP/UDP/ICMP ahead of lwIP's own stack (raw PCBs run
 * before tcp/udp input) and answers with packets crafted to be
 * indistinguishable from a Linux 4.19 host: ISN generation, SYN-ACK option
 * layout, probe responses (nmap T1-T7/ECN/U1/IE), ICMP behaviour, plus a
 * mini TCP session machine that carries real honeypot sessions.
 *
 * Services attach through the mp_xport backend below; the engine itself is
 * brand-agnostic and driven by mp_s419_params_t.
 * ---------------------------------------------------------------------- */

/** Bring up the engine: raw PCBs, timers, secrets. Call once after the
 *  netif is up, before any service starts. Idempotent. */
esp_err_t mp_stack419_init(const mp_s419_params_t *params);

/* Register persona fingerprint overrides and resolve their effective,
 * stable parameter blocks. Call after mp_persona_cfg_init(), before listeners. */
esp_err_t mp_s419_profiles_init(void);
const mp_s419_params_t *mp_s419_params_for_persona(const mp_persona_t *persona);
const mp_s419_params_t *mp_s419_default_params(void);

/** Milliseconds since any inbound IPv4 packet reached the raw intercept
 *  (link-liveness diagnostic). -1 when nothing has ever arrived. */
int64_t mp_s419_rx_age_ms(void);

/** tcpip-thread heartbeat counter (10ms tick); frozen means tcpip wedged. */
uint32_t mp_s419_tick_count(void);

/** Live TCBs across all states (SYN_RECV/established/closing), capped by
 *  S419_MAX_TCBS. A monotonically pinned value under churn means lingering
 *  TIME_WAIT/FIN_WAIT_2 state is accumulating. */
uint16_t mp_s419_tcb_count(void);

/** Configured live-TCB ceiling (stack.tcbs), for capacity alerts. */
uint16_t mp_s419_tcb_cap(void);

/** Lifetime engine counters. Byte counts cover valid inbound TCP IPv4
 *  packets and all successful engine output (TCP/UDP/ICMP). syn_dropped
 *  counts listener SYNs refused by the half-open/TCB ceilings; tx_errors
 *  counts output allocation/send failures. 64-bit reads are diagnostic
 *  snapshots and may very rarely tear while the tcpip thread updates them. */
typedef struct {
    uint64_t rx_bytes;
    uint64_t tx_bytes;
    uint32_t syn_rx;
    uint32_t syn_dropped;
    uint32_t accepts;
    uint32_t retransmits;
    uint32_t rst_sent;
    uint32_t tx_errors;
} mp_s419_stats_t;
void mp_s419_stats(mp_s419_stats_t *stats);

/** Per-state TCB census, refreshed every 10 ms tick (tcpip thread): cheap
 *  to call from any task, up to 10 ms stale. Any pointer may be NULL. */
void mp_s419_state_counts(uint16_t *established, uint16_t *syn_recv,
                          uint16_t *time_wait, uint16_t *other);

/** Mark/unmark a primary-address TCP port as owned by an lwIP-socket
 *  service (esp_http_server in mp_http_ui). The engine passes such traffic
 *  through to lwIP instead of answering with its crafted closed-RST.
 *  Aliases can never host lwIP sockets, so this only affects the primary. */
void mp_s419_passthrough_port(uint16_t port, bool add);

/** The xport backend that routes listeners/connections through the engine. */
extern const mp_xport_backend_t mp_xport_s419;

/* ---- engine-level UDP listeners (management plane) -------------------- */

/** Datagram handler, invoked in the tcpip thread: copy what is needed and
 *  defer real work to a task. Addresses are engine-domain (big-endian
 *  numerics); convert with PP_HTONL for the lwIP convention. */
typedef void (*mp_s419_udp_handler_t)(uint32_t lip, uint32_t rip,
                                      uint16_t lport, uint16_t rport,
                                      const uint8_t *data, size_t len);

/** Register a UDP listener; vaddr is lwIP word order (0 = wildcard). */
esp_err_t mp_s419_udp_listen(uint32_t vaddr, uint16_t port,
                             bool (*allow)(uint32_t src_ip_lwip),
                             mp_s419_udp_handler_t fn);

/* Engine UDP output uses a 1400-byte IPv4 packet buffer. Structured callers
 * must cap their payloads at this limit so a datagram is never cut off in the
 * middle of JSON or another framed message. */
#define MP_S419_UDP_TX_DATA_MAX (1400 - 20 - 8)

/** Send a UDP datagram; callable from any task. */
void mp_s419_udp_send(uint32_t lip, uint32_t rip, uint16_t lport,
                      uint16_t rport, const void *data, size_t len);

/** Debug: dump TCP/UDP listener tables and closed-port counters (CLI). */
void mp_s419_dump_listeners(void);

/** Wire profile bundling the generic nmap "Fingerprint Linux 4.19" params
 *  with this engine — registered into mp_wprof by the app. */
extern const mp_wprof_t mp_wprof_linux419;

#ifdef __cplusplus
}
#endif
