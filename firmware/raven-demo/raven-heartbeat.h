#ifndef RAVEN_HEARTBEAT_H
#define RAVEN_HEARTBEAT_H
#include <stdbool.h>
#include <stdint.h>

#define RAVEN_LED_REG(address) (*(volatile uint32_t *)(address))
#define RAVEN_LED_BIT (1u << 6)

static inline void raven_led_set(bool on)
{
    RAVEN_LED_REG(0x56020c18u) = on ? RAVEN_LED_BIT << 16 : RAVEN_LED_BIT;
}

static inline void raven_led_init(void)
{
    const uint32_t mode = 3u << 12;
    RAVEN_LED_REG(0x56028a5cu) = 1u << 3;
    (void)RAVEN_LED_REG(0x5602825cu);
    raven_led_set(false);
    RAVEN_LED_REG(0x56020c04u) &= ~RAVEN_LED_BIT;
    RAVEN_LED_REG(0x56020c08u) &= ~mode;
    RAVEN_LED_REG(0x56020c0cu) &= ~mode;
    RAVEN_LED_REG(0x56020c00u) = (RAVEN_LED_REG(0x56020c00u) & ~mode) | (1u << 12);
}
#endif