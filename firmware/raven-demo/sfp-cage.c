#include <stdint.h>

#define REG32(address) (*(volatile uint32_t *)(address))
#define GPIOG 0x56021800u
#define GPION 0x56023400u
#define GPIOP 0x56023c00u
#define PWR_SVMCR3 REG32(0x5602483cu)
#define SYST_CSR REG32(0xe000e010u)
#define CAGE_LOG ((volatile uint32_t *)0x34187100u)

#ifdef APP_SFP_TELEMETRY
void sfp_telemetry_sample(unsigned cage, volatile uint32_t *log, _Bool present, uint32_t fault_gpio, unsigned fault_pin);
#define CAGE_SETTLE_INTERVALS 12u
#elif defined(APP_SFP_POWER_PROBE)
#define CAGE_SETTLE_INTERVALS 384u
#else
#define CAGE_SETTLE_INTERVALS 128u
#endif

static void set_mode(uint32_t port, unsigned pin, uint32_t mode)
{
    const unsigned shift = 2u * pin;
    REG32(port + 0x0cu) &= ~(3u << shift);
    REG32(port) = (REG32(port) & ~(3u << shift)) | (mode << shift);
}

static void configure_enable(uint32_t port, unsigned pin)
{
    REG32(port + 0x18u) = 1u << (pin + 16u);
    REG32(port + 0x04u) &= ~(1u << pin);
    set_mode(port, pin, 1u);
}

static uint32_t read_pin(uint32_t port, unsigned pin)
{
    return (REG32(port + 0x10u) >> pin) & 1u;
}

void sfp_cage_test(void)
{
#if APP_SFP_CAGE == 0
    const uint32_t enable_port = GPIOP, fault_port = GPION, los_port = GPIOP;
    const unsigned enable_pin = 3, fault_pin = 0, los_pin = 2, present_pin = 0, tx_fault_pin = 1;
#else
    const uint32_t enable_port = GPION, fault_port = GPIOP, los_port = GPION;
    const unsigned enable_pin = 10, fault_pin = 15, los_pin = 11, present_pin = 12, tx_fault_pin = 14;
#endif

    CAGE_LOG[1] = 1;
    __asm volatile ("dmb" ::: "memory");
    CAGE_LOG[0] = 0x53464330u + APP_SFP_CAGE;
    REG32(0x56028a5cu) = (1u << 6) | (1u << 13) | (1u << 15) | (1u << 18);
    (void)REG32(0x5602825cu);
    /* Release TX_DISABLE so the module pull-up holds the transmitter off. */
    set_mode(GPIOG, 11, 0);
    set_mode(GPION, 9, 0);
    configure_enable(GPIOP, 3);
    configure_enable(GPION, 10);
    set_mode(fault_port, fault_pin, 0);
    set_mode(los_port, los_pin, 0);
    set_mode(GPIOP, present_pin, 0);
    set_mode(GPIOP, tx_fault_pin, 0);

    PWR_SVMCR3 |= 3u;
    for (unsigned attempt = 0; (PWR_SVMCR3 & (3u << 16)) != (3u << 16); ++attempt) {
        if (attempt == 1000000u) {
            CAGE_LOG[1] = 3;
            return;
        }
    }
    PWR_SVMCR3 |= 3u << 8;
    CAGE_LOG[2] = read_pin(fault_port, fault_pin);
    if (!CAGE_LOG[2]) {
        CAGE_LOG[1] = 4;
        return;
    }

    REG32(enable_port + 0x18u) = 1u << enable_pin;
    CAGE_LOG[1] = 7u;
    (void)SYST_CSR;
    for (unsigned interval = 0; interval < CAGE_SETTLE_INTERVALS; ++interval) {
        do {
            if (!read_pin(fault_port, fault_pin)) {
                REG32(enable_port + 0x18u) = 1u << (enable_pin + 16u);
                CAGE_LOG[1] = 5;
                return;
            }
        } while ((SYST_CSR & (1u << 16)) == 0u);
    }
    CAGE_LOG[3] = read_pin(GPIOP, present_pin);
    CAGE_LOG[4] = read_pin(los_port, los_pin);
    CAGE_LOG[5] = read_pin(GPIOP, tx_fault_pin);
#ifdef APP_SFP_TELEMETRY
    sfp_telemetry_sample(APP_SFP_CAGE, CAGE_LOG, CAGE_LOG[3] == 0u, fault_port, fault_pin);
    if (!read_pin(fault_port, fault_pin)) {
        REG32(enable_port + 0x18u) = 1u << (enable_pin + 16u);
        CAGE_LOG[1] = 5u;
        return;
    }
#endif
    REG32(enable_port + 0x18u) = 1u << (enable_pin + 16u);
    __asm volatile ("dmb" ::: "memory");
    CAGE_LOG[1] = 2;
}
