#include <stdbool.h>
#include <stdint.h>

#define REG32(address) (*(volatile uint32_t *)(address))
#define GPIOB 0x56020400u
#define GPIOD 0x56020c00u
#define GPIOE 0x56021000u
#define GPIO_BSRR(port) REG32((port) + 0x18u)
#define GPIO_IDR(port) REG32((port) + 0x10u)
/* RAVEN schematic Rev 1.0, sheet 14, 2026-11-05. */
#define LOAD_ENABLE_PIN 11u  /* PD11, A17 */
#define CORE_ENABLE_PIN 6u   /* PB6, D19 */
#define MANUAL_RESET_PIN 8u  /* PE8 */
#define LOAD_FLT_PIN 5u      /* PD5, A15 */
#define CORE_PGOOD_PIN 13u   /* PB13, A16 */
#define LOAD_ENABLE (1u << LOAD_ENABLE_PIN)
#define CORE_ENABLE (1u << CORE_ENABLE_PIN)
#define MANUAL_RESET (1u << MANUAL_RESET_PIN)
#define LOAD_FLT_N (1u << LOAD_FLT_PIN)
#define CORE_PGOOD (1u << CORE_PGOOD_PIN)
#define SYST_CSR REG32(0xe000e010u)
#define SYST_RVR REG32(0xe000e014u)
#define SYST_CVR REG32(0xe000e018u)
#define SYST_MASK 0x00ffffffu
#define CORE_OVERVOLTAGE_MV 1300u
/* Sheet 11 requires 2 ms after clock stability and a 280 ms supervisor allowance.
   Round upward for the timer's millisecond granularity. */
#define RESET_CLOCK_GUARD_MS 3u
#define SUPERVISOR_RELEASE_WAIT_MS 285u

enum phase { WAIT_MAIN = 1, WAIT_LOAD, WAIT_CORE, RESET_HELD, CLOCK_WAIT, SUPERVISOR_WAIT, RESET_RELEASE_COMMANDED, FAILED,
    PREFLIGHT_INPUT, PREFLIGHT_RESET, PREFLIGHT_CORE_OFF, PREFLIGHT_LOAD_OFF,
    PREFLIGHT_ADC_READY, PREFLIGHT_DONE, INPUT_ENTRY, INPUT_NO_PULL, INPUT_ONLY_DONE, POWER_GOOD_INPUT_DONE, MANUAL_RESET_ONLY_DONE };
enum fault { BAD_CLOCK = 1, ADC_ERROR, MAIN_OR_OFF_TIMEOUT, LOAD_FAULT, LOAD_TIMEOUT, CORE_TIMEOUT, MAIN_OUT_OF_RANGE, LOAD_OUT_OF_RANGE, CORE_OUT_OF_RANGE, CORE_OVERVOLTAGE };

struct stage_event {
    uint32_t phase, ms, main_mv, load_mv, core_mv, gpio_inputs, fault, failed_phase, adc_status;
};

struct diagnostics {
    uint32_t magic, phase, fault, failed_phase;
    uint32_t main_mv, load_mv, core_mv, gpio_inputs;
    uint32_t load_good_ms, core_good_ms, adc_status;
    uint32_t event_count;
    struct stage_event events[8];
};
_Static_assert(sizeof(struct diagnostics) == 336, "Update the SWD reader layout");
/* Separate from ADC calibration scratch at 0x34187000. */
static volatile struct diagnostics *const diag = (volatile struct diagnostics *)0x34187100u;

struct timer {
    uint32_t previous, cycles, ms, cycles_per_ms;
};

uint32_t eth_power_adc_init(void);
bool eth_power_adc_read(unsigned channel, uint32_t *raw);

static void configure_pin(uint32_t port, unsigned pin, bool output, bool drain)
{
    const uint32_t mode_mask = 3u << (2u * pin);
    REG32(port + 0x0cu) &= ~mode_mask;
    if (output) {
        GPIO_BSRR(port) = 1u << (pin + 16u);
        const uint32_t bit = 1u << pin;
        REG32(port + 0x04u) = (REG32(port + 0x04u) & ~bit) | (drain ? bit : 0u);
        REG32(port + 0x08u) &= ~mode_mask;
    }
    REG32(port) = (REG32(port) & ~mode_mask) | ((uint32_t)output << (2u * pin));
}

static void record_stage(enum phase phase, uint32_t ms)
{
    diag->phase = phase;
    const uint32_t index = diag->event_count;
    if (index < 8u) {
        volatile struct stage_event *event = &diag->events[index];
        event->phase = phase;
        event->ms = ms;
        event->main_mv = diag->main_mv;
        event->load_mv = diag->load_mv;
        event->core_mv = diag->core_mv;
        event->gpio_inputs = diag->gpio_inputs;
        event->fault = diag->fault;
        event->failed_phase = diag->failed_phase;
        event->adc_status = diag->adc_status;
        __asm volatile ("dmb" ::: "memory");
        diag->event_count = index + 1u;
    }
}

/* Scratch in the diagnostic itself avoids relying on BSS initialization. */
#define LAST_SAMPLE_MS REG32(0x34187250u)

#ifdef ETH_SFP_LINK
void sfp_link_shutdown(void);
#endif

static _Noreturn void fail(enum fault reason)
{
    GPIO_BSRR(GPIOE) = MANUAL_RESET << 16;
    GPIO_BSRR(GPIOB) = CORE_ENABLE << 16;
    GPIO_BSRR(GPIOD) = LOAD_ENABLE << 16;
#ifdef ETH_SFP_LINK
    sfp_link_shutdown();
    ((volatile uint32_t *)0x34187600u)[1] = 11u;
#endif
    diag->failed_phase = diag->phase;
    diag->fault = reason;
    record_stage(FAILED, LAST_SAMPLE_MS);
    for (;;) {
        __asm volatile ("nop");
    }
}

static uint32_t time_ms(struct timer *timer)
{
    const uint32_t current = SYST_CVR;
    timer->cycles += (timer->previous - current) & SYST_MASK;
    timer->previous = current;
    timer->ms += timer->cycles / timer->cycles_per_ms;
    timer->cycles %= timer->cycles_per_ms;
    return timer->ms;
}

static uint32_t rail_mv(unsigned channel, uint32_t divider_times_ten)
{
    uint32_t raw;
    if (!eth_power_adc_read(channel, &raw)) {
        fail(ADC_ERROR);
    }
    /* Measured external VREF+ is 1796 mV. Saturation exceeds every test window. */
    return (raw * 1796u * divider_times_ten + 1275u) / 2550u;
}

static void sample(void)
{
    diag->main_mv = rail_mv(1, 28);  /* PA1, main 3.3 V */
    diag->load_mv = rail_mv(16, 28); /* PF3, switched 3.3 V */
    diag->core_mv = rail_mv(12, 11); /* PA11, switch-side 1.15 V */
    diag->gpio_inputs = (GPIO_IDR(GPIOD) & LOAD_FLT_N) | (GPIO_IDR(GPIOB) & CORE_PGOOD);
    if (diag->core_mv >= CORE_OVERVOLTAGE_MV) {
        fail(CORE_OVERVOLTAGE);
    }
}

static bool good_3v3(uint32_t mv)
{
    return mv >= 3135u && mv <= 3465u;
}

static bool good_core(void)
{
    return (diag->gpio_inputs & CORE_PGOOD) && diag->core_mv >= 1100u && diag->core_mv <= 1200u;
}

static void check_live(bool load_required, bool core_required)
{
    if (!(diag->gpio_inputs & LOAD_FLT_N)) fail(LOAD_FAULT);
    if (!good_3v3(diag->main_mv)) fail(MAIN_OUT_OF_RANGE);
    if (load_required && !good_3v3(diag->load_mv)) fail(LOAD_OUT_OF_RANGE);
    if (core_required && !good_core()) fail(CORE_OUT_OF_RANGE);
}

#ifdef ETH_POWER_LIVE_INA
bool ina_setup(void);
void ina_sample(void);
bool eth_power_adc_scan_step(unsigned index);

void eth_power_check_during_ina(void)
{
    sample();
    check_live(true, true);
}
#endif

#ifdef ETH_POWER_SPI_PROBE
void eth_spi_probe_reset_log(void);
void eth_spi_probe(void);
#ifdef ETH_SFP1_PEER
void eth_sfp1_peer_sample(uint32_t now);
void sfp_telemetry_sample(unsigned cage, volatile uint32_t *log, bool present,
                          uint32_t fault_gpio, unsigned fault_pin);
#endif
#ifdef ETH_SPI_PORT0
void eth_spi_port0_sample(void);
#ifdef ETH_SFP_FORWARD
void eth_sfp_sample_activity(bool counters_due);
#ifdef ETH_SFP_LIVE
void sfp_telemetry_sample(unsigned cage, volatile uint32_t *log, bool present,
                          uint32_t fault_gpio, unsigned fault_pin);
#endif
#endif
#endif

void eth_power_check_during_spi(void)
{
    sample();
    check_live(true, true);
}
#endif

#ifdef ETH_RGMII_FRAME
void eth_rgmii_frame_step(unsigned now);
#ifdef ETH_RAVEN_STAGE2
#include "raven-dom.h"
#include "raven-heartbeat.h"
#ifdef RAVEN_STANDALONE
bool sfp_cage_online(unsigned lane);
uint32_t sfp_temp_adc_read(unsigned cage, uint32_t *raw);

#define SHADOW_MAGIC 0x53484435u

static void optical_shadow_step(unsigned lane, uint32_t now, const volatile struct raven_dom_sample *sample)
{
    volatile uint32_t *const state = OPTICAL_SHADOW + 1u + SHADOW_WORDS * lane;
    const bool valid = sample->status == 5u;
    unsigned rx = ((unsigned)sample->raw[8] << 8) | sample->raw[9];
#if defined(RAVEN_FRER_SCRIPTED) && RAVEN_BOARD_ID == 2
    volatile uint32_t *const test = RAVEN_FRER_TIMING;
    const bool ramp_active = RAVEN_FRER_TEST == 8u + lane;
    if (ramp_active) {
        /* Policy input in 0.1 uW. The original DOM sample remains intact. */
        /* Approximate a linear dBm ramp with interpolation between 1 dB knots.
           Each knot is 1000 ms apart, from -6 dBm to -16 dBm. */
        static const unsigned ramp[] = {
            2512u, 1995u, 1585u, 1259u, 1000u, 794u, 631u, 501u, 398u, 316u, 251u
        };
        const unsigned interval_ms = 1000u;
        const unsigned age_ms = now - test[4];
        const unsigned elapsed_ms = age_ms > 10000u ? age_ms - 10000u : 0u;
        const unsigned step = elapsed_ms / interval_ms;
        const unsigned last = sizeof(ramp) / sizeof(ramp[0]) - 1u;
        rx = ramp[last];
        if (step < last) {
            const unsigned fraction_ms = elapsed_ms % interval_ms;
            const unsigned delta = ramp[step] - ramp[step + 1u];
            rx = ramp[step] - (delta * fraction_ms + interval_ms / 2u) / interval_ms;
        }
    }
#endif
    const int32_t module_temp = (int16_t)(((unsigned)sample->raw[0] << 8) | sample->raw[1]);
    state[10] = state[5] ? now - state[5] : 0u;
    /* RX power units are 0.1 uW. Enter at -12/-14 dBm, exit at -11/-13 dBm. */
    const uint32_t previous = state[0];
    state[0] &= ~(1u | 2u | 4u | 16u);
    if (!valid || state[10] > 650u || rx > 398u) {
        state[1] = 0u; /* First below-trip timestamp. */
        state[2] = 0u; /* Consecutive valid below-trip reads. */
    }
    if (valid) {
        state[0] |= 16u;
        const bool held_trip = (previous & 4u) && rx < 502u;
        if (held_trip) {
            state[0] |= 4u;
        } else if (rx <= 398u) {
            if (!state[2]) state[1] = now;
            if (state[2] < 5u) ++state[2];
            if (state[2] >= 5u && now - state[1] >= 1000u) state[0] |= 4u;
            else state[0] |= 2u;
        }
        const bool warning = rx <= 631u || ((previous & (1u | 4u)) && rx < 795u);
        if (!(state[0] & 4u) && warning) state[0] |= 1u;
    }
#if defined(RAVEN_FRER_SCRIPTED) && RAVEN_BOARD_ID == 2
    if (ramp_active && test[2] == 2u) {
        if (!test[5] && (state[0] & 1u)) test[5] = now;
        if (state[0] & 4u) {
            test[6] = now;
            test[2] = 3u;
        }
    }
#endif
    if (state[10] > 250u) state[3] = 0u;
    state[5] = now;

    if (!state[8] || now - state[8] >= 1000u) {
        uint32_t raw = 0u;
        state[7] = sfp_temp_adc_read(lane, &raw) == 1u && raw >= 13u && raw < 255u;
        state[6] = raw;
        state[8] = now;
    }
    /* TMP235 nominal 500 mV at 0 C and 10 mV/C. ADC VREF+ is 1796 mV. */
    const uint32_t scaled_board_mv = state[6] * 1796u;
    const bool warm = (valid && module_temp >= 65 * 256) ||
                      (state[7] && scaled_board_mv >= 1150u * 255u);
    const bool warning_clear = (valid || state[7]) &&
                               (!valid || module_temp <= 60 * 256) &&
                               (!state[7] || scaled_board_mv <= 1100u * 255u);
    if (warm) state[0] |= 32u;
    else if (warning_clear) state[0] &= ~32u;

    const bool hot = (valid && module_temp >= 75 * 256) ||
                     (state[7] && scaled_board_mv >= 1250u * 255u);
    const bool cool = (valid || state[7]) &&
                      (!valid || module_temp <= 70 * 256) &&
                      (!state[7] || scaled_board_mv <= 1200u * 255u);
    if (hot) {
        if (!state[3]) state[3] = now;
        if (now - state[3] >= 2000u) state[0] |= 8u;
    } else {
        state[3] = 0u;
        if (cool) state[0] &= ~8u;
    }
    state[9] = (valid || state[7]) ? 1u : 0u;
#ifdef RAVEN_OPTICAL_FAILOVER
    state[0] |= 64u;
#endif
}
#endif
unsigned raven_dom_read(unsigned cage, volatile uint8_t *raw, bool present,
                        uint32_t fault_gpio, unsigned fault_pin);
#endif
#endif

/* Wait at least one millisecond between samples without losing elapsed time in ADC calls. */
static uint32_t next_sample(struct timer *timer)
{
    const uint32_t start = time_ms(timer);
    while (time_ms(timer) == start) {
#if defined(ETH_RGMII_UDP) || defined(ETH_RGMII_IPERF)
        eth_rgmii_frame_step(start);
#endif
    }
    LAST_SAMPLE_MS = time_ms(timer);
    sample();
    LAST_SAMPLE_MS = time_ms(timer);
#ifdef ETH_RAVEN_STAGE2
    raven_led_set((LAST_SAMPLE_MS / 250u & 1u) == 0u);
#endif
    return LAST_SAMPLE_MS;
}

#if defined(ETH_SPI_DRIVER_INIT) || defined(ETH_SPI_WRITE_PROOF) || defined(ETH_SPI_CORE_INIT)
void eth_power_wait_after_spi_config(void)
{
    const unsigned hsi_div_shift = (REG32(0x56028048u) >> 7) & 3u;
    const uint32_t started = SYST_CVR;
    const uint32_t cycles = 5u * (64000u >> hsi_div_shift);
    do {
        sample();
        check_live(true, true);
    } while (((started - SYST_CVR) & SYST_MASK) < cycles);
}
#endif

#if defined(ETH_POWER_PREFLIGHT) || defined(ETH_POWER_INPUT_ONLY)
static void record_preflight(enum phase phase, uint32_t ms)
{
    diag->gpio_inputs = (GPIO_IDR(GPIOD) & LOAD_FLT_N) | (GPIO_IDR(GPIOB) & CORE_PGOOD);
    record_stage(phase, ms);
}
#endif



_Noreturn void eth_power_run(void)
{
#ifdef ETH_LOAD_PULSE
    REG32(0x56028a5cu) = (1u << 1) | (1u << 3); /* GPIO B, D */
    (void)REG32(0x5602825cu);
    configure_pin(GPIOB, CORE_ENABLE_PIN, true, false);
    configure_pin(GPIOD, LOAD_ENABLE_PIN, true, false);
    if ((REG32(0x56028020u) & (3u << 20)) == 0u) {
        const unsigned hsi_div_shift = (REG32(0x56028048u) >> 7) & 3u;
        struct timer pulse_timer = {.cycles_per_ms = 64000u >> hsi_div_shift};
        SYST_CSR = 0;
        SYST_RVR = SYST_MASK;
        SYST_CVR = 0;
        SYST_CSR = 5u;
        pulse_timer.previous = SYST_CVR;
        while (time_ms(&pulse_timer) < 160u) {
        }
        GPIO_BSRR(GPIOD) = LOAD_ENABLE;
        const uint32_t started = time_ms(&pulse_timer);
        while (time_ms(&pulse_timer) - started < 20u) {
        }
        GPIO_BSRR(GPIOD) = LOAD_ENABLE << 16;
    }
    for (;;) {
        __asm volatile ("nop");
    }
#endif
    REG32(0x56028a5cu) = (1u << 1) | (1u << 3) | (1u << 4); /* GPIO B, D, E */
    (void)REG32(0x5602825cu);
    diag->magic = 0;
    diag->fault = 0;
    diag->failed_phase = 0;
    diag->main_mv = 0;
    diag->load_mv = 0;
    diag->core_mv = 0;
    diag->gpio_inputs = 0;
    diag->load_good_ms = 0;
    diag->core_good_ms = 0;
    diag->adc_status = 0;
    LAST_SAMPLE_MS = 0;
    diag->event_count = 0;
#ifdef ETH_POWER_SPI_PROBE
    eth_spi_probe_reset_log();
#endif
#ifdef ETH_POWER_INPUT_ONLY
    record_preflight(INPUT_ENTRY, 0);
    const uint32_t pin_mask = 3u << (2u * LOAD_FLT_PIN);
    REG32(GPIOD + 0x0cu) &= ~pin_mask;
    record_preflight(INPUT_NO_PULL, 0);
    REG32(GPIOD) &= ~pin_mask;
    record_preflight(INPUT_ONLY_DONE, 0);
#ifdef ETH_POWER_PGOOD_INPUT
    configure_pin(GPIOB, CORE_PGOOD_PIN, false, false);
    record_preflight(POWER_GOOD_INPUT_DONE, 0);
#endif
#ifdef ETH_POWER_MANUAL_RESET
    configure_pin(GPIOE, MANUAL_RESET_PIN, true, true);
    record_preflight(MANUAL_RESET_ONLY_DONE, 0);
#endif
    diag->magic = 0x45544850u;
    for (;;) {
        __asm volatile ("nop");
    }
#endif
#ifdef ETH_POWER_PREFLIGHT
    configure_pin(GPIOD, LOAD_FLT_PIN, false, false);
    record_preflight(PREFLIGHT_INPUT, 0);
#else
    configure_pin(GPIOE, MANUAL_RESET_PIN, true, true);
    configure_pin(GPIOB, CORE_ENABLE_PIN, true, false);
    configure_pin(GPIOD, LOAD_ENABLE_PIN, true, false);
    configure_pin(GPIOD, LOAD_FLT_PIN, false, false);
    configure_pin(GPIOB, CORE_PGOOD_PIN, false, false);
    record_stage(WAIT_MAIN, 0);
#endif
    diag->magic = 0x45544850u; /* ETHP */
    /* Establish the CPU timebase before starting SysTick and the rail timers. */
    const uint32_t cpu_switch = 3u << 16;
    const uint32_t cpu_status = 3u << 20;
    if (REG32(0x56028020u) & cpu_status) {
        REG32(0x56028800u) = 1u << 3; /* RCC_CSR.HSIONS */
        for (unsigned attempt = 0; !(REG32(0x56028004u) & (1u << 3)); ++attempt) {
            if (attempt == 1000000u) fail(BAD_CLOCK);
        }
        REG32(0x56028020u) &= ~cpu_switch; /* Select HSI for CPUCLK. */
        for (unsigned attempt = 0; REG32(0x56028020u) & cpu_status; ++attempt) {
            if (attempt == 1000000u) fail(BAD_CLOCK);
        }
        __asm volatile ("dsb\nisb" ::: "memory");
    }
    const unsigned hsi_div_shift = (REG32(0x56028048u) >> 7) & 3u;
    struct timer timer = {.cycles_per_ms = 64000u >> hsi_div_shift};
    SYST_CSR = 0;
    SYST_RVR = SYST_MASK;
    SYST_CVR = 0;
    SYST_CSR = 5u;
    timer.previous = SYST_CVR;

#ifdef ETH_POWER_PREFLIGHT
    while (time_ms(&timer) < 20u) {}
    configure_pin(GPIOB, CORE_PGOOD_PIN, false, false);
    record_preflight(POWER_GOOD_INPUT_DONE, time_ms(&timer));
    while (time_ms(&timer) < 40u) {}
    configure_pin(GPIOE, MANUAL_RESET_PIN, true, true);
    record_preflight(PREFLIGHT_RESET, time_ms(&timer));
    while (time_ms(&timer) < 60u) {}
    configure_pin(GPIOB, CORE_ENABLE_PIN, true, false);
    record_preflight(PREFLIGHT_CORE_OFF, time_ms(&timer));
    while (time_ms(&timer) < 80u) {}
    configure_pin(GPIOD, LOAD_ENABLE_PIN, true, false);
    record_preflight(PREFLIGHT_LOAD_OFF, time_ms(&timer));
    while (time_ms(&timer) < 100u) {}
#endif
    diag->adc_status = eth_power_adc_init();
    if (diag->adc_status != 1u) fail(ADC_ERROR);
#ifdef ETH_POWER_LIVE_INA
    const bool ina_ready = ina_setup(); /* Both switch rails are still off. */
#endif
    timer.previous = SYST_CVR; /* Exclude peripheral setup from the timing window. */
#ifdef ETH_POWER_PREFLIGHT
    const uint32_t adc_ready_ms = time_ms(&timer);
    record_preflight(PREFLIGHT_ADC_READY, adc_ready_ms);
    uint32_t preflight_ms;
    do {
        preflight_ms = next_sample(&timer);
    } while (preflight_ms - adc_ready_ms < 160u);
    record_preflight(PREFLIGHT_DONE, preflight_ms);
    for (;;) {
        __asm volatile ("nop");
    }
#endif
    uint32_t now, safe_since = 0;
    do {
        now = next_sample(&timer);
        if (!good_3v3(diag->main_mv) || diag->load_mv >= 200u || diag->core_mv >= 200u) {
            safe_since = now;
        }
        if (now >= 1000u) fail(MAIN_OR_OFF_TIMEOUT);
    } while (now - safe_since < 160u);

    record_stage(WAIT_LOAD, now);
    GPIO_BSRR(GPIOD) = LOAD_ENABLE;
    const uint32_t enabled_at = time_ms(&timer);
#if defined(ETH_RGMII_IPERF) || defined(ETH_RAVEN_STAGE2)
    const uint32_t load_timeout_ms = 50u;
#else
    const uint32_t load_timeout_ms = 20u;
#endif
    unsigned consecutive = 0;
    do {
        now = next_sample(&timer);
        check_live(false, false);
        consecutive = good_3v3(diag->load_mv) ? consecutive + 1u : 0u;
        if (consecutive < 3u && now - enabled_at >= load_timeout_ms) fail(LOAD_TIMEOUT);
    } while (consecutive < 3u);
    diag->load_good_ms = now - enabled_at;

    record_stage(WAIT_CORE, now);
    GPIO_BSRR(GPIOB) = CORE_ENABLE;
    consecutive = 0;
    do {
        now = next_sample(&timer);
        check_live(true, false);
        if (now - enabled_at >= 85u) fail(CORE_TIMEOUT);
        consecutive = good_core() ? consecutive + 1u : 0u;
    } while (consecutive < 3u);
    diag->core_good_ms = now - enabled_at;

#ifdef ETH_CLOCK_SETTLE_MS
    record_stage(CLOCK_WAIT, now);
    const uint32_t core_good_at = now;
    do {
        now = next_sample(&timer);
        check_live(true, true);
    } while (now - core_good_at < ETH_CLOCK_SETTLE_MS + RESET_CLOCK_GUARD_MS);

    record_stage(SUPERVISOR_WAIT, now);
    GPIO_BSRR(GPIOE) = MANUAL_RESET; /* Open drain: release nMR. */
    const uint32_t released_at = time_ms(&timer);
    do {
        now = next_sample(&timer);
        check_live(true, true);
    } while (now - released_at < SUPERVISOR_RELEASE_WAIT_MS);
#ifdef ETH_POWER_SPI_PROBE
    eth_spi_probe();
    now = time_ms(&timer);
#endif
    record_stage(RESET_RELEASE_COMMANDED, now);
#else
    record_stage(RESET_HELD, now);
#endif

#ifdef ETH_POWER_LIVE_INA
    uint32_t last_ina_ms = now;
    uint32_t last_scan_ms = now;
    unsigned scan_index = 0;
#endif
#ifdef ETH_SPI_PORT0
    uint32_t last_phy_ms = now;
#ifdef ETH_SFP_FORWARD
    uint32_t last_sfp_activity_ms = now;
#ifdef ETH_RAVEN_STAGE2
#ifdef RAVEN_STANDALONE
    const uint32_t dom_poll_interval_ms = 50u; /* Alternate cages, 100 ms nominal per cage. */
#else
    const uint32_t dom_poll_interval_ms = 1000u;
#endif
    uint32_t last_dom_ms = now;
#ifdef RAVEN_STANDALONE
    uint32_t last_sfp_counters_ms = now;
    for (unsigned word = 1u; word <= 2u * SHADOW_WORDS; ++word) OPTICAL_SHADOW[word] = 0u;
    OPTICAL_SHADOW[0] = SHADOW_MAGIC;
#endif
    unsigned dom_cage = 0u;
#endif
#endif
#endif
#ifdef ETH_SFP1_PEER
    volatile uint32_t *const peer_log = (volatile uint32_t *)0x34187900u;
    peer_log[0] = peer_log[8] = peer_log[69] = 0u;
    uint32_t last_peer_check = now, last_peer_ddm = now;
#elif defined(ETH_SFP_LIVE)
    volatile uint32_t *const sfp_logs[] = {
        (volatile uint32_t *)0x34187700u, (volatile uint32_t *)0x34187900u
    };
    for (unsigned i = 0; i < 2u; ++i) {
        sfp_logs[i][0] = 0u;
        sfp_logs[i][8] = 0u;
        sfp_logs[i][69] = 0u;
    }
    uint32_t last_telemetry_ms = now;
    unsigned cage = 0u;
#endif
    for (;;) {
        now = next_sample(&timer);
        check_live(true, true);
#ifdef ETH_SFP1_PEER
        if (now - last_peer_check >= 100u) {
            last_peer_check = now;
            eth_sfp1_peer_sample(now);
        }
        if (REG32(0x34187604u) == 2u && now - last_peer_ddm >= 1000u) {
            last_peer_ddm = now;
            const uint32_t sequence = peer_log[0] + 2u;
            peer_log[0] = peer_log[69] = sequence - 1u;
            __asm volatile ("dmb" ::: "memory");
            sfp_telemetry_sample(1u, peer_log, !(REG32(0x56023c10u) & (1u << 12)),
                                 0x56023c00u, 15u);
            __asm volatile ("dmb" ::: "memory");
            peer_log[69] = peer_log[0] = sequence;
        }
#endif
#ifdef ETH_SPI_PORT0
        if (now - last_phy_ms >= 500u) {
            last_phy_ms = now;
            eth_spi_port0_sample();
        }
#endif
#ifdef ETH_SFP_FORWARD
#ifdef RAVEN_STANDALONE
        if (now - last_sfp_activity_ms >= 25u) {
            last_sfp_activity_ms = now;
            const bool counters_due = now - last_sfp_counters_ms >= 100u &&
#ifdef RAVEN_OPTICAL_FAILOVER
                                      !raven_priority_route(now) &&
#endif
#ifdef RAVEN_FRER_TRIAL
                                      REG32(0x34187924u) == 3u;
#else
                                      REG32(0x34187768u) == 3u;
#endif
            if (counters_due) last_sfp_counters_ms = now;
            eth_sfp_sample_activity(counters_due);
        }
#else
        if (now - last_sfp_activity_ms >= 75u) {
            last_sfp_activity_ms = now;
            eth_sfp_sample_activity(true);
        }
#endif
#endif
#ifdef ETH_RGMII_FRAME
        eth_rgmii_frame_step(now);
#ifdef ETH_RAVEN_STAGE2
        if (REG32(0x34187504u) == 1u && REG32(0x34187768u) != 2u &&
#ifdef RAVEN_OPTICAL_FAILOVER
            !raven_priority_route(now) &&
#endif
            now - last_dom_ms >= dom_poll_interval_ms) {
            last_dom_ms = now;
            volatile struct raven_dom_sample *const sample = RAVEN_DOM + dom_cage;
            const uint16_t next = (uint16_t)(sample->sequence + 1u);
            sample->sequence = 0u;
            sample->status = raven_dom_read(dom_cage, sample->raw,
#ifdef RAVEN_STANDALONE
                sfp_cage_online(dom_cage) &&
#endif
                !(REG32(0x3418767cu + 4u * dom_cage) & 1u),
                dom_cage ? 0x56023c00u : 0x56023400u, dom_cage ? 15u : 0u);
            sample->time_ms = now;
            sample->sequence = next ? next : 1u;
#ifdef RAVEN_STANDALONE
            optical_shadow_step(dom_cage, now, sample);
#endif
            dom_cage ^= 1u;
        }
#endif
#ifdef ETH_SFP_LIVE
        if (REG32(0x34187504u) == 1u && now - last_telemetry_ms >= 1000u) {
            last_telemetry_ms = now;
            volatile uint32_t *const log = sfp_logs[cage];
            const uint32_t sequence = log[0] + 2u;
            log[0] = sequence - 1u;
            log[69] = sequence - 1u;
            __asm volatile ("dmb" ::: "memory");
            const unsigned presence = cage == 0u ? 0u : 12u;
            const bool present = !(REG32(0x56023c10u) & (1u << presence));
            sfp_telemetry_sample(cage, log, present,
                                 cage == 0u ? 0x56023400u : 0x56023c00u,
                                 cage == 0u ? 0u : 15u);
            __asm volatile ("dmb" ::: "memory");
            log[69] = sequence;
            log[0] = sequence;
            cage ^= 1u;
        }
#endif
#endif
#ifdef ETH_POWER_LIVE_INA
        if (scan_index != 0u || now - last_scan_ms >= 100u) {
            if (eth_power_adc_scan_step(scan_index)) {
                scan_index = 0;
                last_scan_ms = now;
            } else {
                ++scan_index;
            }
        }
#if defined(ETH_SFP_LIVE) || defined(RAVEN_STANDALONE)
        const uint32_t ina_interval_ms = 1000u;
#else
        const uint32_t ina_interval_ms = 100u;
#endif
        if (ina_ready &&
#ifdef RAVEN_STANDALONE
            REG32(0x34187768u) != 2u &&
#endif
#ifdef RAVEN_OPTICAL_FAILOVER
            !raven_priority_route(now) &&
#endif
            now - last_ina_ms >= ina_interval_ms) {
            last_ina_ms = now;
            ina_sample();
        }
#endif
    }
}
