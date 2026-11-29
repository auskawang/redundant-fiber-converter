#include <stdbool.h>
#include <stdint.h>

#ifdef ETH_POWER_LIVE_INA
#define APP_ADC_SCAN
#endif

#define REG32(address) (*(volatile uint32_t *)(address))
#define RCC_AHB1ENSR REG32(0x56028A50u)
#define RCC_AHB4ENSR REG32(0x56028A5Cu)
#define RCC_APB4ENSR1 REG32(0x56028A74u)
#define RCC_CCIPR1 REG32(0x56028144u)
#define RIFSC_ADC12_SECURITY REG32(0x54024018u)
#define ADC12_SECURE (1u << 0) /* RISUP 64 in RIFSC_RISC_SECCFGR2. */
#define PWR_SVMCR3 REG32(0x5602483Cu)
#define VREFBUF_CSR REG32(0x56003C00u)


#if defined(APP_ADC_SCAN) || defined(ETH_SFP_LIVE) || defined(RAVEN_STANDALONE)
static uint32_t adc_base = 0x50022000u;
#define ADC_BASE adc_base
#elif defined(APP_ADC2)
#define ADC_BASE 0x50022100u
#else
#define ADC_BASE 0x50022000u
#endif
#if defined(ADC_SENSE_1V15)
#define ADC_SENSE_CHANNEL 8u
#define ADC_GPIO_BASE 0x56020400u
#define ADC_GPIO_CLOCK (1u << 1)
#define ADC_GPIO_PIN 10u
#else
#ifndef ADC_SENSE_CHANNEL
#define ADC_SENSE_CHANNEL 1u
#endif
#define ADC_GPIO_BASE 0x56020000u
#define ADC_GPIO_CLOCK 1u
#define ADC_GPIO_PIN ADC_SENSE_CHANNEL
#endif

#define ADC_GPIO_MODER REG32(ADC_GPIO_BASE)
#define ADC_GPIO_PUPDR REG32(ADC_GPIO_BASE + 0x0Cu)

#define ADC_OR REG32(ADC_BASE + 0xD0u)
#define ADC_ISR REG32(ADC_BASE + 0x00u)
#define ADC_CR REG32(ADC_BASE + 0x08u)
#define ADC_CFGR1 REG32(ADC_BASE + 0x0Cu)
#define ADC_SMPR1 REG32(ADC_BASE + 0x14u)
#define ADC_SMPR2 REG32(ADC_BASE + 0x18u)
#define ADC_COMMON_CCR REG32(0x50022308u)
#define ADC_PCSEL REG32(ADC_BASE + 0x1Cu)
#define ADC_SQR1 REG32(ADC_BASE + 0x30u)
#define ADC_DR REG32(ADC_BASE + 0x40u)
#define ADC_CALFACT REG32(ADC_BASE + 0xC4u)

#ifndef ADC_CLOCK_DIV
#define ADC_CLOCK_DIV 8u
#endif
#ifndef ADC_SAMPLE_CODE
#define ADC_SAMPLE_CODE 7u
#endif

#define ADC_READY (1u << 0)
#define ADC_EOC (1u << 2)
#define ADC_ENABLE (1u << 0)
#define ADC_DISABLE (1u << 1)
#define ADC_START (1u << 2)
#define ADC_CALIBRATE (1u << 31)
#define ADC_ADD_OFFSET (1u << 31)
#define ADC_SUPPLY_MONITOR (1u << 4)
#define ADC_SUPPLY_VALID (1u << 12)
#define ADC_SUPPLY_READY (1u << 20)

#define TELEMETRY_STATUS REG32(0x34187000u)
#define TELEMETRY_RAW REG32(0x34187004u)
#define TELEMETRY_COUNT REG32(0x34187008u)
#define TELEMETRY_VREFINT REG32(0x3418700Cu)


#ifdef ETH_RGMII_IPERF
void eth_rgmii_frame_step(unsigned now);
#define SERVICE_IPERF() eth_rgmii_frame_step(REG32(0x34187250u))
#endif

static bool wait_set(volatile uint32_t *reg, uint32_t mask)
{
    for (unsigned i = 0; i < 1000000u; ++i) {
#ifdef ETH_RGMII_IPERF
        if ((i & 31u) == 0u && reg == &ADC_ISR && mask == ADC_EOC) SERVICE_IPERF();
#endif
        if ((*reg & mask) == mask) {
            return true;
        }
    }
    return false;
}

static bool average(uint32_t *result)
{
    uint32_t sum = 0;
#if defined(APP_ADC_EXTERNAL_ONLY)
    volatile uint32_t *const individual = (volatile uint32_t *)0x34187010u;
#endif
    for (unsigned i = 0; i < 8; ++i) {
        ADC_ISR = ADC_EOC;
        ADC_CR |= ADC_START;
        if (!wait_set(&ADC_ISR, ADC_EOC)) {
            return false;
        }
        const uint32_t raw = ADC_DR & 0xfffu;
        sum += raw;
#if defined(APP_ADC_EXTERNAL_ONLY)
        if (TELEMETRY_STATUS == 1u && TELEMETRY_COUNT == 0u) {
            individual[i] = raw;
        }
#endif
    }
    *result = sum / 8u;
    return true;
}

void adc_rail_init(void)
{
    TELEMETRY_STATUS = 0xe001u;
    TELEMETRY_RAW = 0;
    TELEMETRY_COUNT = 0;
    TELEMETRY_VREFINT = 0;


    #ifdef APP_SFP_TELEMETRY
    RCC_AHB4ENSR = 1u << 18;
#else
    RCC_AHB4ENSR = (1u << 18) | ADC_GPIO_CLOCK;
#endif /* PWR and the selected GPIO port. */
    RCC_APB4ENSR1 = 1u << 15; /* VREFBUF interface */
    (void)REG32(0x56028274u);
    VREFBUF_CSR = (VREFBUF_CSR & ~3u) | 2u; /* External VREF+, high impedance. */

    PWR_SVMCR3 |= ADC_SUPPLY_MONITOR;
    if (!wait_set(&PWR_SVMCR3, ADC_SUPPLY_READY)) {
        return;
    }
    PWR_SVMCR3 |= ADC_SUPPLY_VALID;

#ifndef APP_SFP_TELEMETRY
    ADC_GPIO_PUPDR &= ~(3u << (2u * ADC_GPIO_PIN));
    ADC_GPIO_MODER |= 3u << (2u * ADC_GPIO_PIN);
#endif

    /* RM0486 §3 and §15: a nonsecure ADC cannot close a secure GPIO's analog switch. */
    RIFSC_ADC12_SECURITY |= ADC12_SECURE;
    if (!(RIFSC_ADC12_SECURITY & ADC12_SECURE)) {
        TELEMETRY_STATUS = 0xe007u;
        return;
    }

    /* HSI-derived ADC kernel clock. */
    RCC_CCIPR1 = (RCC_CCIPR1 & ~0xff70u) | ((ADC_CLOCK_DIV - 1u) << 8) | (5u << 4);
    RCC_AHB1ENSR = 1u << 5; /* ADC12 interface */
    (void)REG32(0x56028250u);

    ADC_CR = 0; /* Leave deep-power-down. */
#ifdef APP_ADC_BANDGAP
    ADC_OR |= 1u << 1; /* Internal ADC bandgap, not the VREF+ buffer. */
#endif
    ADC_SMPR1 = ADC_SAMPLE_CODE << (3u * ADC_SENSE_CHANNEL);
#if !defined(APP_ADC2) && !defined(APP_ADC_EXTERNAL_ONLY)
    ADC_SMPR2 = 7u << 21; /* ADC1 internal channel 17, VREFINT. */
    ADC_COMMON_CCR |= 1u << 22;
#endif
#ifdef APP_ADC_NO_PCSEL
    ADC_PCSEL = 0; /* Diagnostic control: intentionally disconnect the external input switch. */
#else
    ADC_PCSEL = 1u << ADC_SENSE_CHANNEL;
#endif
    ADC_SQR1 = ADC_SENSE_CHANNEL << 6; /* One conversion in the regular sequence. */
    ADC_ISR = ADC_READY;
    ADC_CR = ADC_ENABLE;
    TELEMETRY_STATUS = 0xe002u;
    if (!wait_set(&ADC_ISR, ADC_READY)) {
        return;
    }

#ifndef APP_ADC_SKIP_CALIBRATION
    TELEMETRY_STATUS = 0xe003u;
    ADC_CR |= ADC_CALIBRATE;
    ADC_CALFACT = 0;
    uint32_t offset;
    if (!average(&offset)) {
        return;
    }
    if (offset == 0u) {
        ADC_CALFACT = ADC_ADD_OFFSET;
        if (!average(&offset)) {
            return;
        }
    }
    ADC_CALFACT = (ADC_CALFACT & ADC_ADD_OFFSET) | (offset & 0x1ffu);
    ADC_CR &= ~ADC_CALIBRATE;
#endif

    /* DS14791 Table 100 supports this 6.43 kΩ divider in 8-bit mode. */
    ADC_CR |= ADC_DISABLE;
    TELEMETRY_STATUS = 0xe006u;
    for (unsigned i = 0; ADC_CR & ADC_ENABLE; ++i) {
        if (i == 1000000u) {
            return;
        }
    }
    ADC_CFGR1 = (ADC_CFGR1 & ~(3u << 2)) | (2u << 2);
    ADC_ISR = ADC_READY;
    ADC_CR |= ADC_ENABLE;
    if (!wait_set(&ADC_ISR, ADC_READY)) {
        return;
    }
    TELEMETRY_STATUS = 1;
}

void adc_rail_sample(void)
{
    if (TELEMETRY_STATUS == 1u) {
        uint32_t raw;
        if (!average(&raw)) {
            TELEMETRY_STATUS = 0xe004u;
            return;
        }
#if !defined(APP_ADC2) && !defined(APP_ADC_EXTERNAL_ONLY)
        ADC_SQR1 = 17u << 6;
        uint32_t vrefint;
        const bool reference_ok = average(&vrefint);
        ADC_SQR1 = ADC_SENSE_CHANNEL << 6;
        if (!reference_ok) {
            TELEMETRY_STATUS = 0xe005u;
            return;
        }
        TELEMETRY_VREFINT = vrefint;
#endif
        TELEMETRY_RAW = raw;
        TELEMETRY_COUNT++;
    }
}

#ifdef APP_ADC_SCAN
/* Each result follows the table order used by monitor-adc.ps1. */
#define SCAN_MAGIC 0x41444353u
#define SCAN_SEQUENCE REG32(0x34187010u)
#define SCAN_RESULTS ((volatile uint32_t *)0x34187014u)

static const uint8_t scan_channels[] = {1, 0, 8, 10, 11, 12, 13, 14, 15, 16, 18, 18};

static void analog_pins(uint32_t base, uint32_t pins)
{
    REG32(base + 0x0cu) &= ~pins;
    REG32(base) |= pins;
}

#endif

#if defined(APP_ADC_SCAN) || defined(APP_ETH_POWER) || defined(APP_SFP_TELEMETRY)
static bool scan_read(unsigned channel, uint32_t *result)
{
    ADC_PCSEL = channel == 17u ? 0u : 1u << channel;
    ADC_SQR1 = channel << 6;
    /* RM0486 §32.4.3: allow at least four ADC kernel cycles after configuration. */
    for (unsigned i = 0; i < 4000; ++i) {
#ifdef ETH_RGMII_IPERF
        if ((i & 127u) == 0u) SERVICE_IPERF();
#endif
        __asm volatile ("nop");
    }
    return average(result);
}

#if defined(APP_SFP_TELEMETRY) || defined(ETH_SFP_LIVE) || defined(RAVEN_STANDALONE)
uint32_t sfp_temp_adc_read(unsigned cage, uint32_t *raw)
{
    const uint32_t gpio = cage == 0u ? 0x56021800u : 0x56020400u;
    const unsigned pin = cage == 0u ? 15u : 11u;
    const unsigned channel = cage == 0u ? 7u : 4u;
    const unsigned clock = cage == 0u ? 6u : 1u;
    RCC_AHB4ENSR = 1u << clock;
    (void)REG32(0x5602825cu);
    const uint32_t mode = 3u << (2u * pin);
    REG32(gpio + 0x0cu) &= ~mode;
    REG32(gpio) |= mode;
#if defined(ETH_SFP_LIVE) || defined(RAVEN_STANDALONE)
    adc_base = 0x50022100u;
    uint32_t status = 1u;
    if (!(ADC_CR & ADC_ENABLE)) {
        adc_rail_init();
        status = TELEMETRY_STATUS;
    }
#else
    adc_rail_init();
    uint32_t status = TELEMETRY_STATUS;
#endif
    if (status == 1u) {
        ADC_SMPR1 |= 7u << (3u * channel);
        if (!scan_read(channel, raw)) status = 0xe004u;
    }
#if defined(ETH_SFP_LIVE) || defined(RAVEN_STANDALONE)
    adc_base = 0x50022000u;
#endif
    return status;
}
#endif

#ifdef APP_ETH_POWER
bool eth_power_adc_read(unsigned channel, uint32_t *raw)
{
    return scan_read(channel, raw);
}
#endif
#endif


#if defined(APP_ETH_POWER)
uint32_t eth_power_adc_init(void)
{
#ifdef ETH_POWER_LIVE_INA
    void adc_scan_init(void);
    adc_scan_init();
    if (TELEMETRY_STATUS == 1u) {
        /* Preserve the protection channels' original acquisition times. */
        ADC_SMPR1 |= 7u << 3;
        ADC_SMPR2 |= (7u << 6) | (7u << 18);
    }
#else
    adc_rail_init();
    if (TELEMETRY_STATUS != 1u) {
        return TELEMETRY_STATUS;
    }
    RCC_AHB4ENSR = 1u << 5; /* GPIOF */
    (void)REG32(0x5602825cu);
    const uint32_t pa11 = 3u << (2u * 11u);
    const uint32_t pf3 = 3u << (2u * 3u);
    REG32(0x5602000cu) &= ~pa11;
    REG32(0x56020000u) |= pa11;
    REG32(0x5602140cu) &= ~pf3;
    REG32(0x56021400u) |= pf3;
    ADC_SMPR2 = (7u << 6) | (7u << 18); /* ADC1 channels 12 and 16. */
#endif
    return TELEMETRY_STATUS;
}
#endif

#ifdef APP_ADC_SCAN
void adc_scan_init(void)
{
    SCAN_SEQUENCE = 0;
    adc_base = 0x50022100u;
    adc_rail_init();
    const uint32_t adc2_status = TELEMETRY_STATUS;
    adc_base = 0x50022000u;
    adc_rail_init();
    TELEMETRY_COUNT = SCAN_MAGIC;
    if (TELEMETRY_STATUS != 1u) {
        return;
    }
    if (adc2_status != 1u) {
        TELEMETRY_STATUS = 0xe100u | (adc2_status & 0xffu);
        return;
    }

    RCC_AHB4ENSR = (1u << 0) | (1u << 1) | (1u << 5);
    (void)REG32(0x5602825cu);
    analog_pins(0x56020000u, (3u << 0) | (3u << 2) | (3u << 4) |
                (3u << 10) | (3u << 18) | (3u << 20) | (3u << 22) | (3u << 24));
    analog_pins(0x56020400u, 3u << 20);
    analog_pins(0x56021400u, (3u << 6) | (3u << 8) | (3u << 12));

    ADC_PCSEL = 0;
    ADC_SMPR1 = 0x2db6db6du; /* 46.5 cycles per channel. */
    ADC_SMPR2 = 0x2db6db6du;
    adc_base = 0x50022100u;
    ADC_PCSEL = 0;
    ADC_SMPR2 = 5u << 24;
    adc_base = 0x50022000u;
}

#ifdef ETH_POWER_LIVE_INA
/* Return true when the next complete snapshot may begin. */
bool eth_power_adc_scan_step(unsigned index)
{
    if (TELEMETRY_STATUS != 1u) {
        return true;
    }
    if (index == 0u) {
        SCAN_SEQUENCE++;
    }
    const bool last = index == sizeof(scan_channels) - 1u;
    if (last) {
        ADC_PCSEL = 0;
        adc_base = 0x50022100u;
    }
    uint32_t raw;
    const bool ok = scan_read(scan_channels[index], &raw);
    ADC_PCSEL = 0;
    adc_base = 0x50022000u;
    if (ok) {
        SCAN_RESULTS[index] = raw;
    } else {
        TELEMETRY_STATUS = 0xe200u + index;
    }
    if (last || !ok) {
        __asm volatile ("dmb" ::: "memory");
        SCAN_SEQUENCE++;
    }
#ifdef RAVEN_TELEMETRY
    if (last || !ok) {
        const volatile uint32_t *const scan = (const volatile uint32_t *)0x34187000u;
        volatile uint32_t *const published = (volatile uint32_t *)0x34187960u;
        for (unsigned word = 0; word < 17u; ++word) published[word] = scan[word];
        published[17] = SCAN_SEQUENCE;
    }
#endif
    return last || !ok;
}
#endif

void adc_scan_sample(void)
{
    if (TELEMETRY_STATUS != 1u) {
        return;
    }
    SCAN_SEQUENCE++;
    for (unsigned i = 0; i < sizeof(scan_channels); ++i) {
        if (i == sizeof(scan_channels) - 1u) {
            ADC_PCSEL = 0;
            adc_base = 0x50022100u;
        }
        uint32_t raw;
        if (!scan_read(scan_channels[i], &raw)) {
            TELEMETRY_STATUS = 0xe200u + i;
            SCAN_SEQUENCE++;
            return;
        }
        SCAN_RESULTS[i] = raw;
    }
    ADC_PCSEL = 0;
    adc_base = 0x50022000u;
#ifndef APP_ADC_EXTERNAL_ONLY
    uint32_t reference;
    if (!scan_read(17, &reference)) {
        TELEMETRY_STATUS = 0xe205u;
    } else {
        TELEMETRY_VREFINT = reference;
    }
#endif
    SCAN_SEQUENCE++;
}
#endif
