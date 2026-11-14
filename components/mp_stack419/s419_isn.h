#pragma once

#include <stdbool.h>
#include <stdint.h>

/* ISN sequence state is per virtual device, not per engine. This prevents
 * aliases from sharing the net_secret and step counter that scanners can
 * use to correlate otherwise independent fingerprints. */
typedef struct {
    uint8_t  secret[16];
    uint32_t step;
    bool     seeded;
} s419_isn_state_t;

void s419_isn_init(s419_isn_state_t *state);

/* All address/port fields in the same byte order they have on the wire. */
uint32_t s419_isn(s419_isn_state_t *state,
                  uint32_t saddr_nbo, uint32_t daddr_nbo,
                  uint16_t sport_nbo, uint16_t dport_nbo);
