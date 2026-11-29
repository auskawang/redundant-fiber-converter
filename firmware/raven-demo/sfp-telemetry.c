#include <stdbool.h>
#include <stdint.h>

#define REG32(address) (*(volatile uint32_t *)(address))
struct sfp_bus {
    uint32_t gpio;
    uint32_t clock;
    unsigned scl_pin;
    unsigned sda_pin;
};

static const struct sfp_bus buses[] = {
    {0x56020c00u, 1u << 3, 14u, 15u},
    {0x56020800u, 1u << 2, 10u, 11u}
};
#define BUS_GPIO (bus->gpio)
#define BUS_CLOCK (bus->clock)
#define SCL_PIN (bus->scl_pin)
#define SDA_PIN (bus->sda_pin)
#define SCL (1u << SCL_PIN)
#define SDA (1u << SDA_PIN)
#define BUS_MODE_MASK ((3u << (2u * SCL_PIN)) | (3u << (2u * SDA_PIN)))

uint32_t sfp_temp_adc_read(unsigned cage, uint32_t *raw);
#ifdef ETH_SFP_LIVE
void eth_power_check_during_spi(void);
#endif

static void bus_write(const struct sfp_bus *bus, uint32_t pins, bool released)
{
    REG32(BUS_GPIO + 0x18u) = released ? pins : pins << 16;
}

static void delay(void)
{
    for (unsigned i = 0; i < 600u; ++i) __asm volatile ("nop");
}

static bool high_clock(const struct sfp_bus *bus)
{
    bus_write(bus, SCL, true);
    for (unsigned i = 0; i < 1024u; ++i) {
        if (REG32(BUS_GPIO + 0x10u) & SCL) {
            delay();
            return true;
        }
    }
    return false;
}

static bool start(const struct sfp_bus *bus)
{
    bus_write(bus, SDA, true);
    delay();
    if (!high_clock(bus) || !(REG32(BUS_GPIO + 0x10u) & SDA)) return false;
    bus_write(bus, SDA, false);
    delay();
    bus_write(bus, SCL, false);
    return true;
}

static void stop(const struct sfp_bus *bus)
{
    bus_write(bus, SDA, false);
    delay();
    (void)high_clock(bus);
    bus_write(bus, SDA, true);
    delay();
}

static bool cycle(const struct sfp_bus *bus, bool released, bool *input)
{
    bus_write(bus, SDA, released);
    delay();
    const bool ok = high_clock(bus);
    *input = (REG32(BUS_GPIO + 0x10u) & SDA) != 0;
    bus_write(bus, SCL, false);
    return ok;
}

static bool send_byte(const struct sfp_bus *bus, uint8_t value)
{
    bool input;
    for (unsigned i = 0; i < 8u; ++i) {
        if (!cycle(bus, (value & 0x80u) != 0, &input)) return false;
        value <<= 1;
    }
    return cycle(bus, true, &input) && !input;
}

static bool receive_byte(const struct sfp_bus *bus, bool last, uint8_t *value)
{
    bool input;
    uint8_t data = 0;
    for (unsigned i = 0; i < 8u; ++i) {
        if (!cycle(bus, true, &input)) return false;
        data = (uint8_t)((data << 1) | input);
    }
    *value = data;
    return cycle(bus, last, &input);
}

static bool read_page(const struct sfp_bus *bus, uint8_t address, uint8_t offset, volatile uint8_t *bytes,
                      unsigned length, uint32_t fault_gpio, uint32_t fault_mask)
{
    /* Write only the address pointer, then read with a repeated START. */
    bool ok = start(bus) && send_byte(bus, address << 1) && send_byte(bus, offset) &&
              start(bus) && send_byte(bus, (address << 1) | 1u);
    for (unsigned i = 0; ok && i < length; ++i) {
#ifdef ETH_SFP_LIVE
        if ((i & 7u) == 0u) eth_power_check_during_spi();
#endif
        uint8_t data;
        ok = (REG32(fault_gpio + 0x10u) & fault_mask) != 0u &&
             receive_byte(bus, i + 1u == length, &data);
        if (ok) bytes[i] = data;
    }
    stop(bus);
    return ok;
}

#ifndef ETH_RAVEN_STAGE2
void sfp_telemetry_sample(unsigned cage, volatile uint32_t *log, bool present, uint32_t fault_gpio, unsigned fault_pin)
{
    const struct sfp_bus *bus = &buses[cage];
    const uint32_t fault_mask = 1u << fault_pin;
    uint32_t raw = 0;
    log[6] = sfp_temp_adc_read(cage, &raw);
    log[7] = raw;
    for (unsigned i = 61u; i < 69u; ++i) log[i] = 0u;
#ifdef ETH_SFP_LIVE
    const bool cached = log[8] == 4u || log[8] == 6u;
#else
    const bool cached = false;
#endif
    log[8] = 1u; /* Module missing. */
    if (!present || !(REG32(fault_gpio + 0x10u) & fault_mask)) return;

    if (cage == 1u) {
        /* GPIOC's I2C4 pads require the VDDIO4 domain to be de-isolated. */
        volatile uint32_t *const svmcr1 = (volatile uint32_t *)0x56024834u;
        *svmcr1 |= 1u;
        for (unsigned attempt = 0; !(*svmcr1 & (1u << 16)); ++attempt) {
            if (attempt == 1000000u) {
                log[8] = 7u;
                return;
            }
        }
        *svmcr1 |= 1u << 8;
    }
    REG32(0x56028a5cu) = BUS_CLOCK;
    log[62] = REG32(0x5602825cu);
    REG32(BUS_GPIO + 12u) &= ~BUS_MODE_MASK;
    REG32(BUS_GPIO) &= ~BUS_MODE_MASK;
    delay();
    log[63] = REG32(BUS_GPIO + 0x10u);
    if ((log[63] & (SCL | SDA)) != (SCL | SDA)) {
        /* Inputs only. The weak pulls help distinguish floating and driven pads. */
        const uint32_t pulls = REG32(BUS_GPIO + 12u);
        const uint32_t pull_up = (1u << (2u * SCL_PIN)) | (1u << (2u * SDA_PIN));
        REG32(BUS_GPIO + 12u) = pulls | pull_up;
        delay();
        log[67] = REG32(BUS_GPIO + 0x10u);
        REG32(BUS_GPIO + 12u) = pulls | (pull_up << 1);
        delay();
        log[68] = REG32(BUS_GPIO + 0x10u);
        REG32(BUS_GPIO + 12u) = pulls;
    }
    bus_write(bus, SCL | SDA, true);
    REG32(BUS_GPIO + 4u) |= SCL | SDA;
    REG32(BUS_GPIO + 8u) &= ~BUS_MODE_MASK;
    REG32(BUS_GPIO + 12u) &= ~BUS_MODE_MASK;
    REG32(BUS_GPIO) = (REG32(BUS_GPIO) & ~BUS_MODE_MASK) |
                     (1u << (2u * SCL_PIN)) | (1u << (2u * SDA_PIN));

    volatile uint8_t *const id = (volatile uint8_t *)(log + 9);
    volatile uint8_t *const ddm = id + 96;
    /* Sample released line levels while the cage is still powered. */
    delay();
    const uint32_t line_levels = REG32(BUS_GPIO + 0x10u);
    log[61] = ((line_levels & SCL) ? 1u : 0u) |
                    ((line_levels & SDA) ? 2u : 0u);
    log[64] = REG32(BUS_GPIO);
    log[65] = REG32(BUS_GPIO + 4u);
    log[66] = REG32(BUS_GPIO + 0x14u);
    log[8] = 2u; /* Bus held low. */
    if ((line_levels & (SCL | SDA)) == (SCL | SDA)) {
        log[8] = 3u; /* ID read failed. */
        if (cached || read_page(bus, 0x50u, 0u, id, 96u, fault_gpio, fault_mask)) {
            log[8] = 4u; /* ID available. */
            if ((id[92] & 0x44u) == 0x40u) {
                const unsigned offset = cached ? 96u : 0u;
                log[8] = read_page(bus, 0x51u, offset, ddm + offset, 111u - offset, fault_gpio, fault_mask)
                              ? 6u : 5u;
            }
        }
    }
    bus_write(bus, SCL | SDA, true);
    REG32(BUS_GPIO) &= ~BUS_MODE_MASK;
}

#else
/* Read only the capability byte and the live A2h diagnostics window. */
unsigned raven_dom_read(unsigned cage, volatile uint8_t *raw, bool present,
                        uint32_t fault_gpio, unsigned fault_pin)
{
    const struct sfp_bus *bus = &buses[cage];
    const uint32_t fault = 1u << fault_pin;
    if (!present || !(REG32(fault_gpio + 0x10u) & fault)) return 1u;

    if (cage == 1u) {
        REG32(0x56024834u) |= 1u;
        for (unsigned attempt = 0; !(REG32(0x56024834u) & (1u << 16)); ++attempt) {
            if (attempt == 1024u) return 2u;
        }
        REG32(0x56024834u) |= 1u << 8;
    }
    REG32(0x56028a5cu) = BUS_CLOCK;
    REG32(BUS_GPIO) &= ~BUS_MODE_MASK;
    REG32(BUS_GPIO + 12u) &= ~BUS_MODE_MASK;
    bus_write(bus, SCL | SDA, true);
    REG32(BUS_GPIO + 4u) |= SCL | SDA;
    REG32(BUS_GPIO + 8u) &= ~BUS_MODE_MASK;
    REG32(BUS_GPIO) |= (1u << (2u * SCL_PIN)) | (1u << (2u * SDA_PIN));

    uint8_t capability, live[15];
    unsigned status = 2u;
    if (read_page(bus, 0x50u, 92u, &capability, 1u, fault_gpio, fault)) {
        /* This decoder supports internally calibrated modules only. */
        status = 3u;
        if ((capability & 0x70u) == 0x60u) {
            status = 2u;
            if (read_page(bus, 0x51u, 96u, live, sizeof live, fault_gpio, fault)) {
                status = 4u; /* Data not ready. */
                if (!(live[14] & 1u)) {
                    for (unsigned i = 0; i < 10u; ++i) raw[i] = live[i];
                    status = 5u;
                }
            }
        }
    }
    bus_write(bus, SCL | SDA, true);
    REG32(BUS_GPIO) &= ~BUS_MODE_MASK;
    return status;
}
#endif
