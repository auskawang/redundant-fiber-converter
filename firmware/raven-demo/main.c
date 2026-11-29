#include <stdint.h>
#include <stdbool.h>

/* Secure register addresses from ST's stm32n657xx.h. */
#define REG32(address) (*(volatile uint32_t *)(address))
#define RCC_AHB4ENR   REG32(0x5602825Cu)
#define RCC_AHB4ENSR  REG32(0x56028A5Cu)
#define GPIOD_MODER   REG32(0x56020C00u)
#define GPIOD_OTYPER  REG32(0x56020C04u)
#define GPIOD_OSPEEDR REG32(0x56020C08u)
#define GPIOD_PUPDR   REG32(0x56020C0Cu)
#define GPIOD_BSRR    REG32(0x56020C18u)
#define SYST_CSR      REG32(0xE000E010u)
#define SYST_RVR      REG32(0xE000E014u)
#define SYST_CVR      REG32(0xE000E018u)

#define LED_PIN 6u
#define LED_BIT (1u << LED_PIN)
#define LED_MODE_SHIFT (2u * LED_PIN)
#define LED_MODE_MASK (3u << LED_MODE_SHIFT)
#define SYST_COUNTFLAG (1u << 16)
#define SYST_CORE_CLOCK (1u << 2)
#define SYST_ENABLE 1u

static void led_init(void)
{
    RCC_AHB4ENSR = 1u << 3; /* Enable GPIOD and read back to allow the clock to settle. */
    (void)RCC_AHB4ENR;

    GPIOD_BSRR = LED_BIT; /* D1404 is active-low. Preload the off level. */
    GPIOD_OTYPER &= ~LED_BIT;
    GPIOD_OSPEEDR &= ~LED_MODE_MASK;
    GPIOD_PUPDR &= ~LED_MODE_MASK;
    GPIOD_MODER = (GPIOD_MODER & ~LED_MODE_MASK) | (1u << LED_MODE_SHIFT);
}

#ifdef APP_ADC_SCAN
void adc_scan_init(void);
void adc_scan_sample(void);
#endif

static void wait_intervals(unsigned intervals)
{
    /* Each interval is 10 million core cycles.
       Use 10 million cycles per reload to fit in the 24-bit counter. */
    for (unsigned interval = 0; interval < intervals; ++interval) {
#ifdef APP_ADC_SCAN
        adc_scan_sample();
#endif
        while ((SYST_CSR & SYST_COUNTFLAG) == 0u) {
        }
    }
}

#ifdef APP_ADC_RAIL
void adc_rail_init(void);
void adc_rail_sample(void);
#endif

#if defined(APP_SFP0_SWITCH_TEST) || defined(APP_SFP1_SWITCH_TEST)
#ifdef APP_SFP1_SWITCH_TEST
#define SFP_GPIO_BASE 0x56023400u /* GPIO N */
#define SFP_GPIO_CLOCK (1u << 13)
#define SFP_ENABLE_PIN 10u
#define SFP_IO_BANK_BIT 1u /* VDDIO3 in PWR_SVMCR3 */
#define SFP1_GPIOP_BASE 0x56023c00u
#define SFP1_FAULT_PIN (1u << 15)
#define SFP1_LOG ((volatile uint32_t *)0x34187100u)

static uint32_t sfp1_fault_level(void)
{
    return (REG32(SFP1_GPIOP_BASE + 0x10u) & SFP1_FAULT_PIN) != 0u;
}
#else
#define SFP_GPIO_BASE 0x56023C00u /* GPIO P */
#define SFP_GPIO_CLOCK (1u << 15)
#define SFP_ENABLE_PIN 3u
#define SFP_IO_BANK_BIT 0u /* VDDIO2 in PWR_SVMCR3 */
#endif

#define SFP_GPIO_MODER   REG32(SFP_GPIO_BASE)
#define SFP_GPIO_OTYPER  REG32(SFP_GPIO_BASE + 0x04u)
#define SFP_GPIO_OSPEEDR REG32(SFP_GPIO_BASE + 0x08u)
#define SFP_GPIO_PUPDR   REG32(SFP_GPIO_BASE + 0x0Cu)
#define SFP_GPIO_BSRR    REG32(SFP_GPIO_BASE + 0x18u)
#define PWR_SVMCR3      REG32(0x5602483Cu)
#define SFP_IO_MONITOR  (1u << SFP_IO_BANK_BIT)
#define SFP_ENABLE      (1u << SFP_ENABLE_PIN)
#define SFP_MODE_SHIFT  (2u * SFP_ENABLE_PIN)
#define SFP_MODE_MASK   (3u << SFP_MODE_SHIFT)

static void sfp_switch_test(void)
{
    RCC_AHB4ENSR = SFP_GPIO_CLOCK | (1u << 18); /* GPIO port and PWR. */
    (void)RCC_AHB4ENR;
#ifdef APP_SFP1_SWITCH_TEST
    RCC_AHB4ENSR = 1u << 15; /* GPIOP, PP15 is the fault input. */
    (void)RCC_AHB4ENR;
    REG32(SFP1_GPIOP_BASE + 0x0cu) &= ~(3u << 30);
    REG32(SFP1_GPIOP_BASE) &= ~(3u << 30);
    SFP1_LOG[1] = 1;
    SFP1_LOG[0] = 0x53465031u;
#endif
    SFP_GPIO_BSRR = SFP_ENABLE << 16;
    SFP_GPIO_OTYPER &= ~SFP_ENABLE;
    SFP_GPIO_OSPEEDR &= ~SFP_MODE_MASK;
    SFP_GPIO_PUPDR &= ~SFP_MODE_MASK;
    SFP_GPIO_MODER = (SFP_GPIO_MODER & ~SFP_MODE_MASK) | (1u << SFP_MODE_SHIFT);

    uint32_t io_monitor = SFP_IO_MONITOR;
#ifdef APP_SFP1_SWITCH_TEST
    io_monitor |= 1u; /* PP15 is in VDDIO2. */
#endif
    const uint32_t io_ready = io_monitor << 16;
    PWR_SVMCR3 |= io_monitor;
    for (unsigned attempt = 0; (PWR_SVMCR3 & io_ready) != io_ready; ++attempt) {
        if (attempt == 1000000u) {
#ifdef APP_SFP1_SWITCH_TEST
            SFP1_LOG[1] = 3;
#endif
            return; /* Leave enable low if the I/O supply is unavailable. */
        }
    }
    PWR_SVMCR3 |= io_monitor << 8;
    wait_intervals(32); /* Initial off window. */

#ifdef APP_SFP1_SWITCH_TEST
    SFP1_LOG[2] = sfp1_fault_level();
    (void)SYST_CSR;
    SFP_GPIO_BSRR = SFP_ENABLE;
    const uint32_t first_level = sfp1_fault_level();
    uint32_t saw_low = !first_level;
    GPIOD_BSRR = LED_BIT << 16;
    for (unsigned interval = 0; interval < 64u; ++interval) {
        do {
            saw_low |= !sfp1_fault_level();
        } while ((SYST_CSR & SYST_COUNTFLAG) == 0u);
    }
    const uint32_t last_level = sfp1_fault_level();
    SFP1_LOG[3] = first_level;
    SFP1_LOG[4] = last_level;
    SFP1_LOG[5] = saw_low | !last_level;
#else
    SFP_GPIO_BSRR = SFP_ENABLE;
    GPIOD_BSRR = LED_BIT << 16;
    wait_intervals(64);
#endif
    SFP_GPIO_BSRR = SFP_ENABLE << 16;
    GPIOD_BSRR = LED_BIT;
#ifdef APP_SFP1_SWITCH_TEST
    __asm volatile ("dmb" ::: "memory");
    SFP1_LOG[1] = 2;
#endif
    for (;;) {
        __asm volatile ("nop");
    }
}
#endif


bool ina_setup(void);
void ina_sample(void);
void ina_alert_step(void);

#ifdef APP_ETH_POWER
_Noreturn void eth_power_run(void);
#endif

int main(void)
{
#ifdef APP_ETH_POWER
    eth_power_run();
#endif
    led_init();
    SYST_CSR = 0u;
    SYST_RVR = 10000000u - 1u;
    SYST_CVR = 0u;
    SYST_CSR = SYST_CORE_CLOCK | SYST_ENABLE;

#ifdef APP_ADC_RAIL
    adc_rail_init();
#elif defined(APP_ADC_SCAN)
    adc_scan_init();
#endif

#ifdef APP_BOARD_DIAG
    if (ina_setup()) {
        wait_intervals(2);
        for (;;) {
            ina_sample();
            ina_alert_step();
            GPIOD_BSRR = LED_BIT << 16;
            wait_intervals(2);
            GPIOD_BSRR = LED_BIT;
            wait_intervals(2);
        }
    }
#endif

#ifdef APP_INA_DIAG
    if (ina_setup()) {
        wait_intervals(2);
        for (;;) {
            ina_sample();
            GPIOD_BSRR = LED_BIT << 16;
            wait_intervals(4);
            GPIOD_BSRR = LED_BIT;
            wait_intervals(12);
        }
    }
    for (;;) {
        __asm volatile ("nop");
    }
#endif

#ifdef APP_SFP_CAGE
    extern void sfp_cage_test(void);
    sfp_cage_test();
    for (;;) { __asm volatile ("nop"); }
#endif
#if defined(APP_SFP0_SWITCH_TEST) || defined(APP_SFP1_SWITCH_TEST)
    sfp_switch_test();
#elif defined(APP_HEARTBEAT)
    for (;;) {
        for (unsigned pulse = 0; pulse < 2; ++pulse) {
            GPIOD_BSRR = LED_BIT << 16;
            wait_intervals(4);
            GPIOD_BSRR = LED_BIT;
            wait_intervals(4);
        }
#ifdef APP_ADC_RAIL
        adc_rail_sample();
#endif
        wait_intervals(32);
    }
#else
    for (;;) {
        wait_intervals(8);
        GPIOD_BSRR = LED_BIT << 16; /* On */
        wait_intervals(8);
        GPIOD_BSRR = LED_BIT;       /* Off */
    }
#endif
}
