#include "raven-heartbeat.h"

#define SYSTICK_CONTROL RAVEN_LED_REG(0xe000e010u)
#define SYSTICK_RELOAD RAVEN_LED_REG(0xe000e014u)
#define SYSTICK_CURRENT RAVEN_LED_REG(0xe000e018u)

static void boot_wait_ticks(unsigned ticks)
{
    SYSTICK_CURRENT = 0u;
    while (ticks--) {
        while (!(SYSTICK_CONTROL & (1u << 16))) {}
    }
}

static void boot_timer_start(void)
{
    const unsigned hsi_div = (RAVEN_LED_REG(0x56028048u) >> 7) & 3u;
    SYSTICK_CONTROL = 0u;
    SYSTICK_RELOAD = (3200000u >> hsi_div) - 1u; /* 50 ms at the development boot HSI clock. */
    SYSTICK_CURRENT = 0u;
    SYSTICK_CONTROL = 5u;
}

void raven_handoff_start(void)
{
    raven_led_init();
    boot_timer_start();
    for (unsigned flash = 0; flash < 3u; ++flash) {
        raven_led_set(true);
        boot_wait_ticks(1u);
        raven_led_set(false);
        boot_wait_ticks(1u);
    }
    SYSTICK_CONTROL = 0u;
}

_Noreturn void raven_handoff_stalled(void)
{
    boot_timer_start();
    for (;;) {
        raven_led_set(true);
        boot_wait_ticks(2u);
        raven_led_set(false);
        boot_wait_ticks(38u);
    }
}