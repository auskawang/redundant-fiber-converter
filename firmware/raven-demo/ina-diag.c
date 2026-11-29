#include <stdbool.h>
#include <stdint.h>

#define REG32(address) (*(volatile uint32_t *)(address))
#define RCC_AHB4ENSR REG32(0x56028A5Cu)
#define RCC_AHB4ENR REG32(0x5602825Cu)
#define PWR_SVMCR1 REG32(0x56024834u)
#define PWR_SVMCR3 REG32(0x5602483Cu)
#define PORT_A 0x56020000u
#define PORT_C 0x56020800u
#define PORT_P 0x56023C00u
#define SCL (1u << 8)
#define SDA (1u << 9)
#define INA_ADDR 0x40u
#ifdef ETH_POWER_LIVE_INA
#define INA_DATA ((volatile uint32_t *)0x34187300u)
void eth_power_check_during_ina(void);
#endif
#ifndef INA_DATA
#define INA_DATA ((volatile uint32_t *)0x34187100u)
#endif

static void pin_write(uint32_t port, uint32_t bit, bool high)
{
    REG32(port + 0x18u) = high ? bit : bit << 16;
}

static void output_init(uint32_t port, unsigned pin, bool open_drain, bool initial_high)
{
    uint32_t bit = 1u << pin;
    uint32_t shift = 2u * pin;
    pin_write(port, bit, initial_high);
    REG32(port + 0x04u) = (REG32(port + 0x04u) & ~bit) | (open_drain ? bit : 0u);
    REG32(port + 0x08u) &= ~(3u << shift);
    REG32(port + 0x0cu) &= ~(3u << shift);
    REG32(port) = (REG32(port) & ~(3u << shift)) | (1u << shift);
}

static void bus_delay(void)
{
    for (unsigned i = 0; i < 600; ++i) {
        __asm volatile ("nop");
    }
}

static bool wait_high(volatile uint32_t *reg, uint32_t bit)
{
    for (unsigned i = 0; i < 100000u; ++i) {
        if (*reg & bit) {
            return true;
        }
    }
    return false;
}

static bool clock_high(void)
{
    pin_write(PORT_A, SCL, true);
#ifdef ETH_POWER_LIVE_INA
    /* Bound a stuck SCL wait so the rail checks resume promptly. */
    unsigned retries = 1024u;
    while (!(REG32(PORT_A + 0x10u) & SCL) && retries != 0u) {
        --retries;
    }
    if (retries == 0u) {
#else
    if (!wait_high(&REG32(PORT_A + 0x10u), SCL)) {
#endif
        return false;
    }
    bus_delay();
    return true;
}

static bool start(void)
{
    pin_write(PORT_C, SDA, true);
    bus_delay();
    if (!clock_high() || !(REG32(PORT_C + 0x10u) & SDA)) {
        return false;
    }
    pin_write(PORT_C, SDA, false);
    bus_delay();
    pin_write(PORT_A, SCL, false);
    return true;
}

static void stop(void)
{
    pin_write(PORT_C, SDA, false);
    bus_delay();
    (void)clock_high();
    pin_write(PORT_C, SDA, true);
    bus_delay();
}

static bool bit_cycle(bool high, bool *value)
{
    pin_write(PORT_C, SDA, high);
    bus_delay();
    bool ok = clock_high();
    *value = (REG32(PORT_C + 0x10u) & SDA) != 0;
    pin_write(PORT_A, SCL, false);
    return ok;
}

static bool write_byte(uint8_t value)
{
#ifdef ETH_POWER_LIVE_INA
    eth_power_check_during_ina();
#endif
    bool readback;
    for (unsigned i = 0; i < 8; ++i) {
        if (!bit_cycle((value & 0x80u) != 0, &readback)) {
            return false;
        }
        value <<= 1;
    }
    return bit_cycle(true, &readback) && !readback;
}

static bool read_byte(bool last, uint8_t *result)
{
#ifdef ETH_POWER_LIVE_INA
    eth_power_check_during_ina();
#endif
    uint8_t value = 0;
    bool bit;
    for (unsigned i = 0; i < 8; ++i) {
        if (!bit_cycle(true, &bit)) {
            return false;
        }
        value = (uint8_t)((value << 1) | bit);
    }
    *result = value;
    return bit_cycle(last, &bit);
}

static bool read_register(uint8_t reg, volatile uint32_t *result)
{
    uint8_t high;
    uint8_t low;
    bool ok = start() && write_byte(INA_ADDR << 1) && write_byte(reg) &&
              start() && write_byte((INA_ADDR << 1) | 1u) &&
              read_byte(false, &high) && read_byte(true, &low);
    stop();
    if (ok) {
        *result = ((uint32_t)high << 8) | low;
    }
    return ok;
}

bool ina_setup(void)
{
    INA_DATA[0] = 0x494e4134u;
    INA_DATA[1] = 0xe001u;
    INA_DATA[2] = 0;
    INA_DATA[3] = 0;
    INA_DATA[4] = 0;
    INA_DATA[5] = 0;
#ifdef APP_BOARD_DIAG
    INA_DATA[12] = 0;
    INA_DATA[15] = 0;
    INA_DATA[16] = 0;
    INA_DATA[17] = 0;
#endif
    RCC_AHB4ENSR = (1u << 18) | (1u << 15) | (1u << 2) | 1u;
    (void)RCC_AHB4ENR;
    output_init(PORT_P, 9, false, false); /* PP9: INA EN. */
    output_init(PORT_A, 8, true, true);   /* PA8: SCL. */
    output_init(PORT_C, 9, true, true);   /* PC9: SDA. */
#ifdef APP_BOARD_DIAG
    /* PP10 is the shared, externally pulled-up INA ALERT input. */
    REG32(PORT_P + 0x0cu) &= ~(3u << 20);
    REG32(PORT_P) &= ~(3u << 20);
#endif
    PWR_SVMCR3 |= 1u; /* VDDIO2 monitor. */
    PWR_SVMCR1 |= 1u; /* VDDIO4 monitor. */
    if (!wait_high(&PWR_SVMCR3, 1u << 16) || !wait_high(&PWR_SVMCR1, 1u << 16)) {
        return false;
    }
    PWR_SVMCR3 |= 1u << 8;
    PWR_SVMCR1 |= 1u << 8;
    pin_write(PORT_P, 1u << 9, true);
    INA_DATA[1] = 0;
    return true;
}

void ina_sample(void)
{
    if (INA_DATA[1] != 0) {
        return;
    }
    if (!(REG32(PORT_A + 0x10u) & SCL) || !(REG32(PORT_C + 0x10u) & SDA)) {
        INA_DATA[1] = 0xe002u;
        return;
    }
    INA_DATA[2]++;
    if (!read_register(0x7e, &INA_DATA[3]) || !read_register(0x7f, &INA_DATA[4])) {
        INA_DATA[1] = 0xe003u;
    } else if (INA_DATA[3] != 0x5449u || (INA_DATA[4] & 0xfff0u) != 0x4350u) {
        INA_DATA[1] = 0xe004u;
    } else if (!read_register(0x21, &INA_DATA[5])) {
        INA_DATA[1] = 0xe005u;
    } else {
        for (unsigned channel = 0; channel < 3; ++channel) {
            if (!read_register(8u * channel, &INA_DATA[6 + 2 * channel]) ||
                !read_register(8u * channel + 1, &INA_DATA[7 + 2 * channel])) {
                INA_DATA[1] = 0xe006u + channel;
                break;
            }
        }
    }
    INA_DATA[2]++;
}

#ifdef APP_BOARD_DIAG
static bool write_register(uint8_t reg, uint16_t value)
{
    bool ok = start() && write_byte(INA_ADDR << 1) && write_byte(reg) &&
              write_byte((uint8_t)(value >> 8)) && write_byte((uint8_t)value);
    stop();
    return ok;
}

static bool alert_asserted(void)
{
    return !(REG32(PORT_P + 0x10u) & (1u << 10));
}

/* Log-only self-test: deliberately compare the disabled 1.15 V rail with 0.4 V. */
void ina_alert_step(void)
{
    if (INA_DATA[1] != 0 || INA_DATA[2] == 0 || INA_DATA[12] >= 2) {
        return;
    }

    if (INA_DATA[12] == 0) {
        INA_DATA[15] = 0;
        INA_DATA[16] = 0;
        INA_DATA[17] = 0;
        if (INA_DATA[11] >= 250u || alert_asserted() ||
            !write_register(0x06, 250u) || !write_register(0x07, (2u << 3) | 4u)) {
            INA_DATA[12] = 4; /* Precondition or programming problem. */
            return;
        }
        INA_DATA[12] = 1;
        return;
    }

    const bool asserted = alert_asserted();
    const bool flags_ok = read_register(0x22, &INA_DATA[15]);
    const bool disarmed = write_register(0x07, 0);
    INA_DATA[16] = asserted;
    INA_DATA[17] = disarmed && !alert_asserted();
    INA_DATA[12] = (flags_ok && asserted && (INA_DATA[15] & (1u << 12)) &&
                    INA_DATA[17]) ? 2u : 3u;
}
#endif
