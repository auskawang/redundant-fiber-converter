#ifndef RAVEN_DOM_H
#define RAVEN_DOM_H
#include <stdbool.h>
#include <stdint.h>

struct raven_dom_sample {
    uint32_t sequence;
    uint32_t time_ms;
    uint32_t status;
    uint8_t raw[10];
};
_Static_assert(sizeof(struct raven_dom_sample) == 24, "DOM monitor layout");
#define RAVEN_DOM ((volatile struct raven_dom_sample *)0x34187800u)
#define RAVEN_DOM_RECORD_BYTES 13u
#define OPTICAL_SHADOW ((volatile uint32_t *)0x34187860u)
#define SHADOW_WORDS 13u
#define RAVEN_RX_TRIP 4u
#define RAVEN_RX_VALID 16u
#define RAVEN_PEER_RX_TRIP 0x100u
#define RAVEN_PEER_POWER_ENABLED 0x200u
#define RAVEN_PEER_FRER_READY 0x400u
#define RAVEN_PEER_RX_WARNING 0x800u
#define RAVEN_PEER_OTHER_WARNING 0x1000u
#define RAVEN_PEER_OTHER_TRIP 0x2000u
#define RAVEN_FRER_PEER_FRESH_MS 1000u
#define RAVEN_FRER_SETUP (*(volatile const uint32_t *)0x34187924u)
#define RAVEN_FRER_FIBERS ((1u << 5) | (1u << 6))
#define RAVEN_FRER_MASK_WORD 55u
#define RAVEN_FRER_TRIP_WORD 56u
#define RAVEN_FRER_SINGLE_WORD 57u
#define RAVEN_FRER_ERROR_WORD 58u
#define RAVEN_FRER_TEST (*(volatile uint32_t *)0x341877ecu)
#define RAVEN_FRER_TIMING ((volatile uint32_t *)0x341879b0u)
#ifdef RAVEN_FRER_WARNING
static inline bool raven_local_rx_warning(unsigned lane, uint32_t now)
{
#if defined(RAVEN_FRER_SCRIPTED) && RAVEN_BOARD_ID == 2
    if (RAVEN_FRER_TEST == 2u + 2u * lane) return true;
#endif
    const volatile uint32_t *const state = OPTICAL_SHADOW + 1u + SHADOW_WORDS * lane;
    return (state[0] & (RAVEN_RX_VALID | 1u)) == (RAVEN_RX_VALID | 1u) &&
           now - state[5] <= 650u;
}
#endif
static inline bool raven_local_rx_trip(unsigned lane, uint32_t now)
{
#if defined(RAVEN_FRER_SCRIPTED) && RAVEN_BOARD_ID == 2
    if (RAVEN_FRER_TEST == 3u + 2u * lane) return true;
#endif
    const volatile uint32_t *const state = OPTICAL_SHADOW + 1u + SHADOW_WORDS * lane;
    return (state[0] & (RAVEN_RX_VALID | RAVEN_RX_TRIP)) ==
           (RAVEN_RX_VALID | RAVEN_RX_TRIP) && now - state[5] <= 650u;
}
#ifdef RAVEN_OPTICAL_FAILOVER
static inline unsigned raven_priority_route(uint32_t now)
{
    const volatile uint32_t *const management = (volatile uint32_t *)0x34187700u;
    if (management[26] == 2u && management[29]) return management[29];
    if (RAVEN_BOARD_ID == 2u && management[49] && now - management[50] <= 500u) {
        const unsigned lane = management[49] - 2u;
        const volatile uint32_t *const peer = management + 4u + 9u * lane;
        if ((peer[5] & 0xc0u) == 0x40u) return management[49];
    }
    return 0u;
}
#endif
#endif