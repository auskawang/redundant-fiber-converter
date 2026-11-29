#include <stdbool.h>
#include <stdint.h>

#define REG32(address) (*(volatile uint32_t *)(address))
#define RIFSC_SPI4_SECURITY REG32(0x54024010u)
#define SPI4_SECURE (1u << 3) /* STM32N6 RISUP 3 */
#define RCC_SPI4_CLKSEL REG32(0x56028164u)
#define RCC_APB2ENR REG32(0x5602826cu)
#define SPI4_CLOCK (1u << 13)
#define SPI4_KERNEL_HSI (5u << 16)
#define SPI4_CONFIG1 ((6u << 28) | 7u)
#define SPI4_CONFIG2 ((1u << 31) | (1u << 26) | (1u << 22))
#define SPI4_BASE 0x52003400u
#define SPI_CR1 REG32(SPI4_BASE)
#define SPI_CR2 REG32(SPI4_BASE + 0x04u)
#define SPI_CFG1 REG32(SPI4_BASE + 0x08u)
#define SPI_CFG2 REG32(SPI4_BASE + 0x0cu)
/* SPI4 offset 0x10 is IER. See SPI_TypeDef in stm32n657xx.h. */
#define SPI_SR REG32(SPI4_BASE + 0x14u)
#define SPI_IFCR REG32(SPI4_BASE + 0x18u)
#define SPI_TX (*(volatile uint8_t *)(SPI4_BASE + 0x20u))
#define SPI_RX (*(volatile uint8_t *)(SPI4_BASE + 0x30u))
#define SPE 1u
#define CSTART (1u << 9)
#define SSI (1u << 12)
#define RXP (1u << 0)
#define TXP (1u << 1)
#define EOT (1u << 3)
#define TXTF (1u << 4)
#define SPI_ERRORS ((1u << 6) | (1u << 8) | (1u << 9))
#define GPIOB 0x56020400u
#define GPIOE 0x56021000u
#define CS_BSRR REG32(GPIOB + 0x18u)
#define PROBE ((volatile uint32_t *)0x34187340u)
#define PROBE_MAGIC 0x53504934u

void eth_power_check_during_spi(void);
#if defined(ETH_SPI_DRIVER_INIT) || defined(ETH_SPI_WRITE_PROOF) || defined(ETH_SPI_CORE_INIT)
void eth_power_wait_after_spi_config(void);
#endif

static void spi_pin(uint32_t port, unsigned pin, unsigned mode)
{
    const unsigned shift = 2u * pin;
    const uint32_t mask = 3u << shift;
    const unsigned af_shift = 4u * (pin % 8u);
    const uint32_t afr = port + 0x20u + 4u * (pin / 8u);
    REG32(port + 4u) &= ~(1u << pin);
    REG32(port + 8u) &= ~mask;
    REG32(port + 12u) &= ~mask;
    if (mode == 2u) {
        REG32(afr) = (REG32(afr) & ~(15u << af_shift)) | (5u << af_shift);
    }
    REG32(port) = (REG32(port) & ~mask) | (mode << shift);
}

static unsigned spi_init(void)
{
    REG32(0x56028a5cu) = (1u << 1) | (1u << 4); /* GPIO B, E */
    (void)REG32(0x5602825cu);
    RIFSC_SPI4_SECURITY |= SPI4_SECURE;
    PROBE[5] = RIFSC_SPI4_SECURITY;
    if (!(PROBE[5] & SPI4_SECURE)) return 5u;

    RCC_SPI4_CLKSEL = (RCC_SPI4_CLKSEL & ~(7u << 16)) | SPI4_KERNEL_HSI;
    REG32(0x56028a6cu) = SPI4_CLOCK;
    PROBE[6] = RCC_APB2ENR;
    PROBE[7] = RCC_SPI4_CLKSEL;
    if (!(PROBE[6] & SPI4_CLOCK) || (PROBE[7] & (7u << 16)) != SPI4_KERNEL_HSI) return 6u;

    SPI_CR1 = SSI;
    SPI_CFG1 = SPI4_CONFIG1; /* HSI / 128, 8-bit data. */
    SPI_CFG2 = SPI4_CONFIG2; /* AFCNTR, software NSS, master, mode 0. */
    PROBE[8] = SPI_CFG1;
    PROBE[9] = SPI_CFG2;
    if (PROBE[8] != SPI4_CONFIG1 || PROBE[9] != SPI4_CONFIG2) return 7u;
    CS_BSRR = 1u;
    spi_pin(GPIOB, 0, 1);
    spi_pin(GPIOB, 7, 2);
    spi_pin(GPIOE, 13, 2);
    spi_pin(GPIOE, 2, 2);
    return 0;
}

static bool wait_flag(uint32_t flag)
{
    for (unsigned i = 0; i < 20000u; ++i) {
        const uint32_t status = SPI_SR;
        if (status & SPI_ERRORS) return false;
        if (status & flag) return true;
    }
    return false;
}

static bool transfer(const uint8_t *tx, uint8_t *rx, unsigned length)
{
    SPI_IFCR = EOT | TXTF | SPI_ERRORS;
    SPI_CR2 = length;
    SPI_CR1 = SSI | SPE;
    CS_BSRR = 1u << 16;
    SPI_CR1 |= CSTART;
    PROBE[10] = SPI_CR1;
    bool ok = true;
    for (unsigned i = 0; i < length; ++i) {
        PROBE[11] = TXP;
        if (!wait_flag(TXP)) { ok = false; break; }
        SPI_TX = tx[i];
        PROBE[11] = RXP;
        if (!wait_flag(RXP)) { ok = false; break; }
        rx[i] = SPI_RX;
    }
    if (ok) {
        PROBE[11] = EOT;
        ok = wait_flag(EOT);
    }
    if (ok) PROBE[11] = 0;
    PROBE[4] = SPI_SR;
    CS_BSRR = 1u;
    SPI_IFCR = EOT | TXTF | SPI_ERRORS;
    SPI_CR1 = SSI;
    eth_power_check_during_spi();
    return ok;
}

#define STATUS_FRAME_BYTES 22u
#define RAW_FRAME_WORD 14u
#define IDENTITY_WORD (RAW_FRAME_WORD + (STATUS_FRAME_BYTES + 3u) / 4u)
#define WRITE_PROOF_WORD (IDENTITY_WORD + 3u)
#define CORE_LOG_WORD (WRITE_PROOF_WORD + 3u)
#define PORT0_LOG_WORD (CORE_LOG_WORD + 4u)
#define FORWARD_LOG_WORD (PORT0_LOG_WORD + 9u)
#define FORWARD_STATS_WORD (FORWARD_LOG_WORD + 2u)
#define FORWARD_CONFIG_WORD (FORWARD_STATS_WORD + 13u)
#define FORWARD_LED_WORD (FORWARD_CONFIG_WORD + 10u)
#define PROBE_WORDS (FORWARD_LED_WORD + 1u)

static bool read_status_frame(uint8_t *rx)
{
    /* Byte address 0x4020 becomes word address 0x001008. */
    static const uint8_t tx[STATUS_FRAME_BYTES] = {0x00, 0x10, 0x08};
    return transfer(tx, rx, sizeof(tx));
}

#ifndef ETH_SPI_DRIVER_INIT
static uint32_t status_payload(const uint8_t *rx)
{
    return ((uint32_t)rx[18] << 24) | ((uint32_t)rx[19] << 16) |
           ((uint32_t)rx[20] << 8) | rx[21];
}

#endif

#if !defined(ETH_SPI_READ_ONLY) && !defined(ETH_SPI_DRIVER_INIT)
static bool read_status(uint32_t *status)
{
    uint8_t rx[STATUS_FRAME_BYTES];
    if (!read_status_frame(rx)) return false;
    *status = status_payload(rx);
    return true;
}
#endif

#if defined(ETH_SPI_READ_ONLY) || defined(ETH_SPI_DRIVER_INIT)
static void log_raw_frame(const uint8_t *rx)
{
    for (unsigned i = 0; i < STATUS_FRAME_BYTES; ++i) {
        PROBE[RAW_FRAME_WORD + i / 4u] |= (uint32_t)rx[i] << (8u * (i % 4u));
    }
}
#endif

#ifdef ETH_SPI_PROOF
static unsigned read_proof(uint8_t *rx)
{
    /* Read-only CHIP_ID and BUILDID addresses from the supplied register notes. */
    static const uint8_t id_frame[STATUS_FRAME_BYTES] = {0x00, 0x10, 0x00};
    static const uint8_t build_frame[STATUS_FRAME_BYTES] = {0x00, 0x10, 0x06};

    PROBE[2] = status_payload(rx);
    if (!read_status_frame(rx)) return 3u;
    PROBE[3] = status_payload(rx);
    if (PROBE[2] != 0x0fu || PROBE[3] != PROBE[2]) return 13u;

    if (!transfer(id_frame, rx, sizeof(id_frame))) return 3u;
    PROBE[IDENTITY_WORD] = status_payload(rx);
    if (!transfer(id_frame, rx, sizeof(id_frame))) return 3u;
    PROBE[IDENTITY_WORD + 1u] = status_payload(rx);
    if (!transfer(build_frame, rx, sizeof(build_frame))) return 3u;
    PROBE[IDENTITY_WORD + 2u] = status_payload(rx);

    const uint32_t id = PROBE[IDENTITY_WORD];
    return id == PROBE[IDENTITY_WORD + 1u] && (id & 1u) && ((id >> 12) & 0xffffu) == 0x6455u
        ? 12u : 13u;
}
#endif

#ifdef ETH_SPI_WRITE_PROOF
static unsigned verify_padding_write(void)
{
    /* SPI proof already established big-endian payloads and 15 padding bytes. */
    static const uint8_t set_two[] = {0x80, 0x10, 0x08, 0, 0, 0, 2};
    static const uint8_t set_fifteen[] = {0x80, 0x10, 0x08, 0, 0, 0, 15};
    static const uint8_t read_two[3u + 2u + 4u] = {0x00, 0x10, 0x08};
    uint8_t rx[STATUS_FRAME_BYTES];
    uint32_t steps = 0;
    if (transfer(set_two, rx, sizeof(set_two))) {
        steps |= 1u;
        eth_power_wait_after_spi_config();
        if (transfer(read_two, rx, sizeof(read_two))) {
            steps |= 2u;
            PROBE[WRITE_PROOF_WORD] = ((uint32_t)rx[5] << 24) | ((uint32_t)rx[6] << 16) |
                                    ((uint32_t)rx[7] << 8) | rx[8];
        }
    }

    /* Restore the original setting even if the short read fails. */
    if (transfer(set_fifteen, rx, sizeof(set_fifteen))) {
        steps |= 4u;
    }
    eth_power_wait_after_spi_config();
    if (read_status_frame(rx)) {
        steps |= 8u;
        PROBE[WRITE_PROOF_WORD + 1u] = status_payload(rx);
    }
    PROBE[WRITE_PROOF_WORD + 2u] = steps;
    return steps == 15u && PROBE[WRITE_PROOF_WORD] == 2u && PROBE[WRITE_PROOF_WORD + 1u] == 15u
        ? 14u : 15u;
}
#endif

#ifdef ETH_SPI_CORE_INIT
/* Microchip LAN9645x Linux MFD SYS base and DSA generated register offsets. */
#define SYS_RESET_CFG (0x2c000u + 4160u)
#define SYS_RAM_INIT (0x2c000u + 4492u)
#define CORE_ENA 1u
#define RAM_INIT (1u << 1)
#define READ_HEADER(address) (uint8_t)(((address) >> 18) & 0x7fu), (uint8_t)((address) >> 10), (uint8_t)((address) >> 2)

static bool core_read(const uint8_t *tx, unsigned log_index)
{
    uint8_t rx[STATUS_FRAME_BYTES];
    if (!transfer(tx, rx, sizeof(rx))) return false;
    PROBE[CORE_LOG_WORD + log_index] = status_payload(rx);
    return PROBE[CORE_LOG_WORD + log_index] != UINT32_MAX;
}

static bool core_write(uint32_t address, uint32_t value)
{
    const uint8_t tx[] = {
        (uint8_t)(0x80u | ((address >> 18) & 0x7fu)), (uint8_t)(address >> 10), (uint8_t)(address >> 2),
        (uint8_t)(value >> 24), (uint8_t)(value >> 16), (uint8_t)(value >> 8), (uint8_t)value
    };
    uint8_t rx[sizeof(tx)];
    return transfer(tx, rx, sizeof(tx));
}

#ifdef ETH_SPI_FORWARD
static bool reset_switch_before_forwarding(void)
{
    /* Linux MFD resets the whole LAN9645x through GCB:SOFT_RST.SWC_RST. */
    const uint32_t soft_reset = 0x4010u;
    const uint32_t reset_bit = 1u << 1;
    static const uint8_t reset_frame[STATUS_FRAME_BYTES] = {READ_HEADER(0x4010u)};
    static const uint8_t id_frame[STATUS_FRAME_BYTES] = {READ_HEADER(0x4000u)};
    uint8_t rx[STATUS_FRAME_BYTES];
    if (!core_write(soft_reset, reset_bit)) return false;
    for (unsigned attempt = 0; attempt < 20u; ++attempt) {
        eth_power_wait_after_spi_config();
        if (transfer(reset_frame, rx, sizeof(rx)) && !(status_payload(rx) & reset_bit) &&
            read_status_frame(rx) && status_payload(rx) == 15u &&
            transfer(id_frame, rx, sizeof(rx)) && status_payload(rx) == PROBE[IDENTITY_WORD]) return true;
    }
    return false;
}
#endif

static unsigned initialize_switch_core(void)
{
#ifdef ETH_SPI_FORWARD
    if (!reset_switch_before_forwarding()) return 24u;
#endif
    static const uint8_t reset_cfg[STATUS_FRAME_BYTES] = {READ_HEADER(SYS_RESET_CFG)};
    static const uint8_t ram_init[STATUS_FRAME_BYTES] = {READ_HEADER(SYS_RAM_INIT)};
    if (!core_read(reset_cfg, 0)) return 17u;
    const uint32_t original = PROBE[CORE_LOG_WORD];
    if (original & CORE_ENA) return 18u;
    if (!core_read(ram_init, 1) || (PROBE[CORE_LOG_WORD + 1u] & RAM_INIT)) return 19u;
    if (!core_write(SYS_RAM_INIT, RAM_INIT)) return 20u;
    for (unsigned poll = 1; poll <= 20u; ++poll) {
        PROBE[CORE_LOG_WORD + 3u] = poll;
        eth_power_wait_after_spi_config();
        if (!core_read(ram_init, 1)) return 21u;
        if (!(PROBE[CORE_LOG_WORD + 1u] & RAM_INIT)) {
            if (!core_write(SYS_RESET_CFG, original | CORE_ENA) || !core_read(reset_cfg, 2) ||
                !(PROBE[CORE_LOG_WORD + 2u] & CORE_ENA)) return 23u;
            return 16u;
        }
    }
    return 22u;
}
#endif

#ifdef ETH_SPI_PORT0
/* LAN9645x Linux binding: port 0 uses internal MIIM1 at 0x40bc and PHY address 1. */
#define CUPHY_COMMON_CFG 0x10048u
#define CUPHY_RESET_N 1u
#define MIIM1_STATUS 0x40bcu
#define MIIM1_CMD (MIIM1_STATUS + 8u)
#define MIIM1_DATA (MIIM1_STATUS + 12u)
#define MIIM_PENDING (1u << 2)
#define MIIM_BUSY (1u << 3)
#define MIIM_DATA_ERROR (3u << 16)
#ifndef ETH_SPI_PHY_ADDRESS
#define ETH_SPI_PHY_ADDRESS 1u
#endif
#define PHY_READ ((1u << 31) | (1u << 2))

static bool miim_read_word(const uint8_t *tx, unsigned index)
{
    uint8_t rx[STATUS_FRAME_BYTES];
    if (!transfer(tx, rx, sizeof(rx))) return false;
    PROBE[PORT0_LOG_WORD + index] = status_payload(rx);
    return PROBE[PORT0_LOG_WORD + index] != UINT32_MAX;
}

static bool miim_wait_clear(uint32_t mask)
{
    static const uint8_t tx[STATUS_FRAME_BYTES] = {READ_HEADER(MIIM1_STATUS)};
    for (unsigned attempt = 0; attempt < 20u; ++attempt) {
        if (!miim_read_word(tx, 3)) return false;
        if (!(PROBE[PORT0_LOG_WORD + 3u] & mask)) return true;
    }
    return false;
}

static bool phy_read(unsigned phy, unsigned reg, uint32_t *value)
{
    static const uint8_t tx[STATUS_FRAME_BYTES] = {READ_HEADER(MIIM1_DATA)};
    if (!miim_wait_clear(MIIM_PENDING) || !core_write(MIIM1_CMD, PHY_READ | (phy << 25) | (reg << 20)) ||
        !miim_wait_clear(MIIM_BUSY | MIIM_PENDING) || !miim_read_word(tx, 4) ||
        (PROBE[PORT0_LOG_WORD + 4u] & MIIM_DATA_ERROR)) return false;
    *value = PROBE[PORT0_LOG_WORD + 4u] & 0xffffu;
    return true;
}

static void release_copper_phy_reset(void)
{
    PROBE[PORT0_LOG_WORD + 8u] = ETH_SPI_PHY_ADDRESS;
    static const uint8_t tx[STATUS_FRAME_BYTES] = {READ_HEADER(CUPHY_COMMON_CFG)};
    const bool readable = miim_read_word(tx, 6);
    const uint32_t original = PROBE[PORT0_LOG_WORD + 6u];
    if (!readable ||
        !core_write(CUPHY_COMMON_CFG, original & ~CUPHY_RESET_N) ||
        !core_write(CUPHY_COMMON_CFG, original | CUPHY_RESET_N) ||
        !miim_read_word(tx, 7) || !(PROBE[PORT0_LOG_WORD + 7u] & CUPHY_RESET_N)) {
        PROBE[PORT0_LOG_WORD] = 5u;
        __asm volatile ("dmb" ::: "memory");
        PROBE[PORT0_LOG_WORD + 5u] = 2u;
    }
}

#endif

#ifdef ETH_SPI_FORWARD
/* Byte addresses from LAN9645x MFD resources and generated DSA register definitions. */
#define ANA_BASE 0x140000u
#define PGID(index) (ANA_BASE + 27648u + 8u * (index))
#define SRC_MASK(port) PGID(80u + (port))
#define ANA_PORT_CFG(port) (ANA_BASE + 24576u + 256u * (port) + 112u)
#define ANA_FLOODING (ANA_BASE + 27136u + 68u)
#define ANA_VLAN_CFG(port) (ANA_BASE + 24576u + 256u * (port))
#ifdef ETH_RAVEN_STAGE2
#define ANA_DROP_CFG(port) (ANA_VLAN_CFG(port) + 4u)
#define ANA_VLANMASK (ANA_BASE + 27136u + 8u)
#endif
#define REW_TAG_CFG(port) (0x18000u + 4096u + 128u * (port) + 4u)
#define ANA_VLAN_PORT_MASK (ANA_BASE + 23680u + 60u)
#define ANA_VLANACCESS (ANA_BASE + 23680u + 64u)
#define ANA_VLANTIDX (ANA_BASE + 23680u + 68u)
#define BENCH_VID 1u
#ifdef ETH_RGMII_FRAME
#define BENCH_PEER_PORT 7u
#define FRAME_LOG ((volatile uint32_t *)0x34187500u)
void eth_rgmii_frame_reset(void);
bool eth_rgmii_frame_start(void);
#else
#define BENCH_PEER_PORT 1u
#endif
#define BENCH_PORTS (1u | (1u << BENCH_PEER_PORT))
#define VLAN_CMD_READ 1u
#define VLAN_CMD_WRITE 2u
#define VLAN_CMD_INIT 3u
#define DEV_BASE(port) (0x38000u + 0x4000u * (port))
#define QSYS_PORT_MODE(port) (0x100000u + 14336u + 88u + 4u * (port))
#ifdef RAVEN_COPPER_AUTO
static unsigned raven_copper_port = 2u; /* No linked copper port selected yet. */
#define RAVEN_COPPER_PORT raven_copper_port
#elif !defined(RAVEN_COPPER_PORT)
#define RAVEN_COPPER_PORT 0u
#endif
#define RAVEN_COPPER_MASK (1u << RAVEN_COPPER_PORT)
#define HSIO_HW_CFG (0x30000u + 72u)
#define CUPHY_PORT_CFG(port) (0x10000u + 12u + 20u + 4u * (port))

#endif

#if defined(ETH_SPI_FORWARD) || defined(ETH_RGMII_CLOCK) || defined(ETH_SFP_LINK)
static bool read_switch_reg_raw(uint32_t address, uint32_t *value)
{
    uint8_t tx[STATUS_FRAME_BYTES];
    tx[0] = (uint8_t)((address >> 18) & 0x7fu);
    tx[1] = (uint8_t)(address >> 10);
    tx[2] = (uint8_t)(address >> 2);
    volatile uint8_t *padding = tx + 3u;
    for (unsigned i = 0; i < STATUS_FRAME_BYTES - 3u; ++i) padding[i] = 0;

    uint8_t rx[STATUS_FRAME_BYTES];
    if (!transfer(tx, rx, sizeof(rx))) return false;
    *value = status_payload(rx);
    return true;
}

static bool read_switch_reg(uint32_t address, uint32_t *value)
{
    return read_switch_reg_raw(address, value) && *value != UINT32_MAX;
}

static bool set_switch_bits(uint32_t address, uint32_t mask, uint32_t value)
{
#ifdef ETH_SFP_LINK
    ((volatile uint32_t *)0x34187600u)[10] = address;
#endif
#if defined(ETH_SPI_FORWARD) || defined(ETH_RGMII_CLOCK)
    PROBE[FORWARD_LOG_WORD + 1u] = address;
#endif
    uint32_t actual;
    const bool transferred = read_switch_reg(address, &actual) &&
                             core_write(address, (actual & ~mask) | value) &&
                             read_switch_reg(address, &actual);
#ifdef ETH_SFP_LINK
    ((volatile uint32_t *)0x34187600u)[12] = transferred ? actual : UINT32_MAX;
#endif
    return transferred && (actual & mask) == value;
}

#endif

#ifdef ETH_RGMII_CLOCK
#define RGMII_LOG ((volatile uint32_t *)0x34187460u)
#define RGMII_MAGIC 0x52474d43u
#define RGMII_HSIO_CFG 0x30048u
#define RGMII0_CFG 0x30054u
#define DEV7_CLOCK_CFG 0x54000u
#define DEV7_MAC_MODE 0x54018u
#define ETH_RCC_BASE 0x56028000u
#define ETH_GPIOF 0x56021400u

static void eth_pin(uint32_t port, unsigned pin, unsigned function)
{
    const uint32_t mode_mask = 3u << (2u * pin);
    const unsigned af_shift = 4u * (pin % 8u);
    const uint32_t afr = port + 0x20u + 4u * (pin / 8u);
    REG32(port + 4u) &= ~(1u << pin);
    REG32(port + 8u) |= mode_mask;
    REG32(port + 12u) &= ~mode_mask;
    REG32(afr) = (REG32(afr) & ~(15u << af_shift)) |
                               (function << af_shift);
    REG32(port) = (REG32(port) & ~mode_mask) | (2u << (2u * pin));
}

static unsigned setup_rgmii_clocks(void)
{
    const uint32_t pll4_on = 1u << 11;
    const uint32_t ic12_enable = 1u << 11;
    const uint32_t clock_mask = (1u << 24) | (1u << 20) | (7u << 16) | (3u << 12);
    const uint32_t clock_select = (1u << 24) | (1u << 16) | (2u << 12);
    const uint32_t eth_gates = 15u << 22;
    const uint32_t dev7_gmii = 1u << 8;
    const uint32_t select_dev4 = 1u << 10;

    if (REG32(ETH_RCC_BASE) & pll4_on) return 2u; /* Leave an in-use PLL alone. */
    if (REG32(ETH_RCC_BASE + 0x240u) & ic12_enable) return 3u;
    const unsigned hsi_shift = (REG32(ETH_RCC_BASE + 0x48u) >> 7) & 3u;
    const unsigned divm = 8u >> hsi_shift;
    /* Divide HSI to 8 MHz, multiply by 125, then divide by 4 and 2. */
    REG32(ETH_RCC_BASE + 0xb0u) = (divm << 20) | (125u << 8);
    REG32(ETH_RCC_BASE + 0xb4u) = 0u;
    REG32(ETH_RCC_BASE + 0xb8u) = (1u << 30) | (4u << 27) | (2u << 24) | (1u << 2);
    REG32(ETH_RCC_BASE + 0x800u) = pll4_on;
    for (unsigned attempt = 0; !(REG32(ETH_RCC_BASE + 4u) & pll4_on); ++attempt) {
        if (attempt == 1000000u) return 4u;
    }
    REG32(ETH_RCC_BASE + 0xf0u) = 3u << 28; /* IC12 from PLL4, divide by one. */
    REG32(ETH_RCC_BASE + 0x240u) |= ic12_enable;
    REG32(ETH_RCC_BASE + 0x148u) = (REG32(ETH_RCC_BASE + 0x148u) & ~clock_mask) | clock_select;
    RGMII_LOG[3] = REG32(ETH_RCC_BASE + 0x148u);
    if ((RGMII_LOG[3] & clock_mask) != clock_select ||
        !(REG32(ETH_RCC_BASE + 0x240u) & ic12_enable) ||
        (REG32(ETH_RCC_BASE + 0xf0u) & 0x30ff0000u) != (3u << 28)) return 5u;

    /* ETH1 is RISUP60. Grant secure register access as for SPI4. */
    REG32(0x54024014u) |= 1u << 28;
    if (!(REG32(0x54024014u) & (1u << 28))) return 6u;
    REG32(ETH_RCC_BASE + 0xa60u) = eth_gates;
    if ((REG32(ETH_RCC_BASE + 0x260u) & eth_gates) != eth_gates) return 6u;

    uint32_t value;
    if (!set_switch_bits(RGMII_HSIO_CFG, select_dev4 | dev7_gmii, dev7_gmii) ||
        !read_switch_reg(RGMII_HSIO_CFG, &value)) return 7u;
    RGMII_LOG[4] = value;
    /* Managed GPIO22 needs ALT1 for RGMII0_TXC after strap sampling. */
    const uint32_t txc_pin = 1u << 22;
    const uint32_t gpio_alt = 0x4028u + 0x40u;
    if (!set_switch_bits(gpio_alt + 4u, txc_pin, 0u) ||
        !set_switch_bits(gpio_alt + 8u, txc_pin, 0u) ||
        !set_switch_bits(gpio_alt, txc_pin, txc_pin)) return 12u;
    /* Gigabit TX clock, release RGMII RX/TX reset. Keep DLL skew for the frame test. */
    if (!set_switch_bits(RGMII0_CFG, 0x1fu, 1u << 2) ||
        !read_switch_reg(RGMII0_CFG, &value)) return 8u;
    RGMII_LOG[5] = value;
    if (!set_switch_bits(DEV7_MAC_MODE, 0x11u, 0x11u) ||
        !set_switch_bits(DEV7_CLOCK_CFG, 1u << 3, 0u) ||
        !set_switch_bits(DEV7_CLOCK_CFG, 0xffu, 1u)) return 9u;

    /* Set 1 Gb/s full duplex with the MAC frame engine disabled. */
    volatile uint32_t *const mac = (volatile uint32_t *)0x58036000u;
    *mac = (*mac & ~((1u << 15) | (1u << 14) | 3u)) | (1u << 13);
    RGMII_LOG[6] = *mac;
    if ((RGMII_LOG[6] & ((7u << 13) | 3u)) != (1u << 13)) return 10u;

    REG32(0x56028a5cu) = 1u << 5;
    (void)REG32(0x5602825cu);
    eth_pin(ETH_GPIOF, 7u, 11u); /* Switch TXC to STM ETH1 RX_CLK. */
    eth_pin(ETH_GPIOF, 0u, 12u); /* STM ETH1 GTX_CLK to switch RXC. */
    return 1u;
}
#endif

#ifdef ETH_SPI_FORWARD
static bool vlan_table_idle(void)
{
    PROBE[FORWARD_LOG_WORD + 1u] = ANA_VLANACCESS;
    for (unsigned attempt = 0; attempt < 512u; ++attempt) {
        uint32_t access;
        if (!read_switch_reg(ANA_VLANACCESS, &access)) return false;
        if (!(access & 3u)) return true;
    }
    return false;
}

static bool vlan_table_command(uint32_t command)
{
    PROBE[FORWARD_LOG_WORD + 1u] = ANA_VLANACCESS;
    return core_write(ANA_VLANACCESS, command) && vlan_table_idle();
}

static bool configure_bench_vlan(uint32_t vid, uint32_t members, bool initialize)
{
    const uint32_t entry = vid | (1u << 12) | (1u << 18)
#ifdef RAVEN_FRER_TRIAL
                           | (vid == 10u ? 1u << 14 : 0u)
#endif
                           ;
    uint32_t selected_index, actual_entry, actual_members;

    PROBE[FORWARD_CONFIG_WORD + 8u] = 1u;
    if (!vlan_table_idle() || (initialize && !vlan_table_command(VLAN_CMD_INIT))) return false;

    /* The index and member mask are command operands. Verify the table after READ. */
    PROBE[FORWARD_CONFIG_WORD + 8u] = 2u;
    PROBE[FORWARD_LOG_WORD + 1u] = ANA_VLANTIDX;
    if (!core_write(ANA_VLANTIDX, entry)) return false;
    PROBE[FORWARD_LOG_WORD + 1u] = ANA_VLAN_PORT_MASK;
    if (!core_write(ANA_VLAN_PORT_MASK, members)) return false;
    PROBE[FORWARD_CONFIG_WORD + 8u] = 3u;
    if (!vlan_table_command(VLAN_CMD_WRITE)) return false;

    PROBE[FORWARD_CONFIG_WORD + 8u] = 4u;
    PROBE[FORWARD_LOG_WORD + 1u] = ANA_VLANTIDX;
    if (!core_write(ANA_VLANTIDX, vid) ||
        !read_switch_reg(ANA_VLANTIDX, &selected_index)) return false;
    PROBE[FORWARD_CONFIG_WORD] = selected_index;
    if ((selected_index & 0xfffu) != vid) return false;
    PROBE[FORWARD_LOG_WORD + 1u] = ANA_VLAN_PORT_MASK;
    if (!core_write(ANA_VLAN_PORT_MASK, 0u) || !vlan_table_command(VLAN_CMD_READ)) return false;

    PROBE[FORWARD_CONFIG_WORD + 8u] = 5u;
    PROBE[FORWARD_LOG_WORD + 1u] = ANA_VLANTIDX;
    if (!read_switch_reg(ANA_VLANTIDX, &actual_entry)) return false;
    PROBE[FORWARD_CONFIG_WORD] = actual_entry;


    PROBE[FORWARD_CONFIG_WORD + 8u] = 6u;
    PROBE[FORWARD_LOG_WORD + 1u] = ANA_VLAN_PORT_MASK;
    if (!read_switch_reg(ANA_VLAN_PORT_MASK, &actual_members)) return false;
    PROBE[FORWARD_CONFIG_WORD + 1u] = actual_members;
    /* The command may advance V_INDEX. It was verified before issuing READ. */
    if ((actual_entry & 0x7f000u) != (entry & 0x7f000u)) {
        PROBE[FORWARD_CONFIG_WORD + 8u] = 5u;
        PROBE[FORWARD_LOG_WORD + 1u] = ANA_VLANTIDX;
        return false;
    }
    if ((actual_members & 0x3ffu) != members) return false;

    PROBE[FORWARD_CONFIG_WORD] = (actual_entry & 0x7f000u) | (selected_index & 0xfffu);
    return true;
}

static bool configure_switch_mac(unsigned port, uint32_t vid)
{
    const uint32_t dev = DEV_BASE(port);
    const uint32_t queue_mask = (1u << 19) | (7u << 15) | (1u << 13) | (0xffu << 5);
    const uint32_t port_reset = 1u << 3;
    const uint32_t mac_reset = (1u << 7) | (1u << 6);
    /* Match the port-down/link-up sequence: release port reset before MAC reset. */
    return set_switch_bits(dev, port_reset | mac_reset, port_reset | mac_reset) &&
           set_switch_bits(ANA_VLAN_CFG(port), 0x1fffffu, vid) &&
           set_switch_bits(REW_TAG_CFG(port), 3u << 7, 0) &&
           set_switch_bits(ANA_PORT_CFG(port), 0x7fu, 0x70u | port) &&
           set_switch_bits(dev + 24u, 0x11u, 0x11u) &&
           set_switch_bits(dev + 28u, 0xffffu, 1518u) && /* Untagged Ethernet with FCS. */
           set_switch_bits(dev + 40u, 0x1fffu, 0x621u) &&
           (port >= 5u || set_switch_bits(CUPHY_PORT_CFG(port), 1u, 1u)) &&
           set_switch_bits(dev + 20u, 0x11u, 0x11u) &&
           set_switch_bits(dev, port_reset, 0u) &&
           set_switch_bits(dev, 0xffu, 1u) &&
           set_switch_bits(QSYS_PORT_MODE(port), queue_mask, (1u << 19) | (1u << 15) | (1u << 13));
}

#if !defined(ETH_RGMII_FRAME) || defined(ETH_SFP_FORWARD)
static void configure_rj45_leds(void)
{
    /* GPIO controller base 0x4028, ALT group offset 0x20 * 2,
       then three 32-bit ALT registers per bank. */
    const uint32_t egpio_alt = 0x4028u + 0x40u + 12u;
    const uint32_t led_pins = 0xfu << (47u - 32u);
    const uint32_t led_drive_mode = 3u << 2;
    const uint32_t led_blink_mode = 3u;
    const uint32_t individual_led_mode = 1u; /* Bench verified: green link, amber activity. */
    const uint32_t phy0_led_cfg = 0x10000u + 12u + 40u;
    const uint32_t previous_address = PROBE[FORWARD_LOG_WORD + 1u];

    /* Use open-drain cathode drive and select the PHY blink mode. */
    const bool ok = set_switch_bits(phy0_led_cfg, led_drive_mode | led_blink_mode, individual_led_mode) &&
                    set_switch_bits(phy0_led_cfg + 4u, led_drive_mode | led_blink_mode, individual_led_mode) &&
                    set_switch_bits(egpio_alt, led_pins, 0u) &&
                    set_switch_bits(egpio_alt + 8u, led_pins, 0u) &&
                    set_switch_bits(egpio_alt + 4u, led_pins, led_pins);
    PROBE[FORWARD_LED_WORD] = ok ? 1u : PROBE[FORWARD_LOG_WORD + 1u];
    PROBE[FORWARD_LOG_WORD + 1u] = previous_address;
}

#endif

#ifndef ETH_SFP_FORWARD
static bool capture_port_config(unsigned port)
{
    const unsigned slot = port ? 1u : 0u;
    const uint32_t addresses[] = {DEV_BASE(port), DEV_BASE(port) + 20u, QSYS_PORT_MODE(port)};
    for (unsigned index = 0; index < 3u; ++index) {
        uint32_t value;
        PROBE[FORWARD_LOG_WORD + 1u] = addresses[index];
        if (!read_switch_reg(addresses[index], &value)) return false;
        PROBE[FORWARD_CONFIG_WORD + 3u + 3u * slot + index] = value;
    }
    return true;
}

#endif
#define SYS_COUNTER_BASE 0x2c000u
#define SYS_STAT_CFG (SYS_COUNTER_BASE + 4160u + 132u)

static bool select_counter_port(unsigned port)
{
    uint32_t view;
    return core_write(SYS_STAT_CFG, port) && read_switch_reg(SYS_STAT_CFG, &view) &&
           (view & 0x3ffu) == port;
}

static bool verify_counter_windows(void)
{
    const uint32_t probe[] = {0x1234u, 0x5678u};
    uint32_t original[2];
    for (unsigned port = 0; port < 2u; ++port) {
        if (!select_counter_port(port ? BENCH_PEER_PORT : RAVEN_COPPER_PORT) || !read_switch_reg(SYS_COUNTER_BASE, &original[port])) return false;
    }

    bool pass = true;
    unsigned writes = 0;
    for (unsigned port = 0; port < 2u; ++port) {
        if (!select_counter_port(port ? BENCH_PEER_PORT : RAVEN_COPPER_PORT)) {
            pass = false;
            break;
        }
        ++writes; /* Restore even if the SPI write reports an error. */
        if (!core_write(SYS_COUNTER_BASE, probe[port])) {
            pass = false;
            break;
        }
    }
    if (pass) {
        for (unsigned port = 0; port < 2u; ++port) {
            uint32_t actual;
            if (!select_counter_port(port ? BENCH_PEER_PORT : RAVEN_COPPER_PORT) || !read_switch_reg(SYS_COUNTER_BASE, &actual) ||
                actual != probe[port]) pass = false;
        }
    }
    for (unsigned port = 0; port < writes; ++port) {
        uint32_t restored;
        if (!select_counter_port(port ? BENCH_PEER_PORT : RAVEN_COPPER_PORT) || !core_write(SYS_COUNTER_BASE, original[port]) ||
            !read_switch_reg(SYS_COUNTER_BASE, &restored) || restored != original[port]) pass = false;
    }
    return pass;
}

static bool setup_forwarding(void)
{
    /* Clear source forwarding for all physical ports and the CPU source. */
    for (unsigned port = 0; port < 10u; ++port) {
        if (!set_switch_bits(SRC_MASK(port), 0x3ffu, 0)) return false;
    }
#ifdef ETH_SFP_FORWARD
#ifdef ETH_RAVEN_STAGE2
    const unsigned ports[] = {RAVEN_COPPER_PORT, 5u, 6u, 7u};
#ifdef RAVEN_STANDALONE
    const uint32_t masks[] = {0u, 1u << 7, 1u << 7, (1u << 5) | (1u << 6)};
#if defined(RAVEN_FRER_WARNING)
    const uint32_t data_members = RAVEN_COPPER_MASK;
#elif defined(RAVEN_FRER_TRIAL)
    const uint32_t data_members = RAVEN_COPPER_MASK | (1u << 5);
#else
    const uint32_t data_members = RAVEN_COPPER_MASK | (1u << 5) | (1u << 6);
#endif
#else
    const uint32_t masks[] = {1u << 5, RAVEN_COPPER_MASK | (1u << 7), 1u << 7, (1u << 5) | (1u << 6)};
    const uint32_t data_members = RAVEN_COPPER_MASK | (1u << 5);
#endif
    const uint32_t all = RAVEN_COPPER_MASK | (1u << 5) | (1u << 6) | (1u << 7);
    if (!set_switch_bits(HSIO_HW_CFG, (1u << 1) | (1u << 8) | (RAVEN_COPPER_MASK << 1), (1u << 1) | (1u << 8) | (RAVEN_COPPER_MASK << 1)) ||
        !configure_bench_vlan(1u, data_members, true) ||
        !configure_bench_vlan(101u, (1u << 5) | (1u << 7), false) ||
        !configure_bench_vlan(102u, (1u << 6) | (1u << 7), false) ||
        !set_switch_bits(ANA_VLANMASK, 0x3ffu, all) ||
        !set_switch_bits(PGID(59u), 0x3ffu, all) ||
        !set_switch_bits(ANA_FLOODING, 0x3ffffu, (59u << 12) | (59u << 6) | 59u)) return false;
    for (unsigned i = 0; i < 4u; ++i) {
        const unsigned port = ports[i];
        if (!set_switch_bits(PGID(port), 0x3ffu, 1u << port) ||
            !configure_switch_mac(port, port == RAVEN_COPPER_PORT ? 1u : 0u) ||
            !set_switch_bits(ANA_VLAN_CFG(port), (1u << 20) | (3u << 18),
                             (1u << 20) | (1u << 18)) ||
            !set_switch_bits(ANA_DROP_CFG(port), 0x7cu, port == RAVEN_COPPER_PORT ? 0x3cu : 0x4cu) ||
            !set_switch_bits(REW_TAG_CFG(port), 0x1e0u, port == RAVEN_COPPER_PORT ? 0u : 0x1e0u) ||
            !set_switch_bits(DEV_BASE(port) + 28u, 0xffffu, port == RAVEN_COPPER_PORT ? 1518u : 1522u)) return false;
    }
    for (unsigned i = 0; i < 4u; ++i) {
        if (!set_switch_bits(SRC_MASK(ports[i]), 0x3ffu, masks[i])) return false;
    }
    return true;
#elif defined(ETH_RAVEN_BRIDGE)
    const unsigned ports[] = {0u, 5u, 7u};
    const uint32_t members = (1u << 0) | (1u << 5) | (1u << 7);
    if (!set_switch_bits(HSIO_HW_CFG, (1u << 1) | (1u << 8), (1u << 1) | (1u << 8)) ||
        !configure_bench_vlan(1u, members, true) ||
        !set_switch_bits(PGID(59u), 0x3ffu, members) ||
        !set_switch_bits(ANA_FLOODING, 0x3ffffu, (59u << 12) | (59u << 6) | 59u)) return false;
    for (unsigned i = 0; i < 3u; ++i) {
        const uint32_t port_bit = 1u << ports[i];
        if (!set_switch_bits(PGID(ports[i]), 0x3ffu, port_bit) ||
            !configure_switch_mac(ports[i], 1u)) return false;
    }
    for (unsigned i = 0; i < 3u; ++i) {
        if (!set_switch_bits(SRC_MASK(ports[i]), 0x3ffu, members & ~(1u << ports[i]))) return false;
    }
    return true;
#else
    /* Flooding is constrained by both VLAN membership and the source mask. */
    const unsigned ports[] = {0u, 5u, 6u, 7u};
    const uint32_t first_pair = (1u << 0) | (1u << 5);
    const uint32_t second_pair = (1u << 6) | (1u << 7);
    if (!set_switch_bits(HSIO_HW_CFG, (1u << 1) | (1u << 8), (1u << 1) | (1u << 8)) ||
        !configure_bench_vlan(1u, first_pair, true) ||
        !configure_bench_vlan(2u, second_pair, false) ||
        !set_switch_bits(PGID(59u), 0x3ffu, first_pair | second_pair) ||
        !set_switch_bits(ANA_FLOODING, 0x3ffffu, (59u << 12) | (59u << 6) | 59u)) return false;
    for (unsigned i = 0; i < 4u; ++i) {
        if (!set_switch_bits(PGID(ports[i]), 0x3ffu, 1u << ports[i]) ||
            !configure_switch_mac(ports[i], 1u + i / 2u)) return false;
    }
    for (unsigned i = 0; i < 4u; ++i) {
        if (!set_switch_bits(SRC_MASK(ports[i]), 0x3ffu, 1u << ports[i ^ 1u])) return false;
    }
    return true;
#endif
#else
    /* Unknown unicast, broadcast and ordinary multicast use one bench group. */
    const uint32_t flood_group = 59u;
    /* HSIO GMII_ENA starts at bit 1. Enable the two bench ports. */
    const uint32_t copper_gmii = BENCH_PORTS << 1;
    if (!set_switch_bits(HSIO_HW_CFG, copper_gmii, copper_gmii) ||
        !configure_bench_vlan(BENCH_VID, BENCH_PORTS, true) ||
        !set_switch_bits(PGID(flood_group), 0x3ffu, BENCH_PORTS) ||
        !set_switch_bits(PGID(0), 0x3ffu, 1u) ||
        !set_switch_bits(PGID(BENCH_PEER_PORT), 0x3ffu, 1u << BENCH_PEER_PORT) ||
        !set_switch_bits(ANA_FLOODING, 0x3ffffu, (flood_group << 12) | (flood_group << 6) | flood_group) ||
        !configure_switch_mac(0, BENCH_VID) || !configure_switch_mac(BENCH_PEER_PORT, BENCH_VID) ||
        !capture_port_config(0) || !capture_port_config(BENCH_PEER_PORT)) return false;

    uint32_t flood_members;
    PROBE[FORWARD_LOG_WORD + 1u] = PGID(flood_group);
    if (!read_switch_reg(PGID(flood_group), &flood_members)) return false;
    PROBE[FORWARD_CONFIG_WORD + 2u] = flood_members;

    if (set_switch_bits(SRC_MASK(0), 0x3ffu, 1u << BENCH_PEER_PORT) && set_switch_bits(SRC_MASK(BENCH_PEER_PORT), 0x3ffu, 1u)) return true;
    const uint32_t failed_address = PROBE[FORWARD_LOG_WORD + 1u];
    (void)set_switch_bits(SRC_MASK(0), 0x3ffu, 0);
    (void)set_switch_bits(SRC_MASK(BENCH_PEER_PORT), 0x3ffu, 0);
    PROBE[FORWARD_LOG_WORD + 1u] = failed_address;
    return false;
#endif
}

#ifndef ETH_RGMII_IPERF
static void sample_forward_counters(void)
{
    /* Datasheet SYS:STAT:CNT indices. STAT_VIEW selection leaves counters intact. */
    static const uint8_t counter[] = {0x00, 0x03, 0x80, 0x83, 0x07, 0x08};
    const uint32_t sequence = PROBE[FORWARD_STATS_WORD];
    PROBE[FORWARD_STATS_WORD] = (sequence & 0x7fffffffu) | 1u;
    for (unsigned port = 0; port < 2u; ++port) {
        if (!select_counter_port(port ? BENCH_PEER_PORT : RAVEN_COPPER_PORT)) {
            PROBE[FORWARD_STATS_WORD] = 0x80000000u;
            return;
        }
        for (unsigned index = 0; index < sizeof(counter); ++index) {
            uint32_t value;
            if (!read_switch_reg(SYS_COUNTER_BASE + 4u * counter[index], &value)) {
                PROBE[FORWARD_STATS_WORD] = 0x80000000u;
                return;
            }
            PROBE[FORWARD_STATS_WORD + 1u + port * sizeof(counter) + index] = value;
        }
    }
    __asm volatile ("dmb" ::: "memory");
    PROBE[FORWARD_STATS_WORD] = ((sequence & 0x7ffffffeu) + 2u) & 0x7fffffffu;
}

#endif

#ifdef ETH_RGMII_FRAME
static bool configure_rgmii_data(void)
{
    if (RGMII_LOG[1] != 1u) return false;

    /* Select RGMII0 on the switch data/control pads after reset straps latch. */
    const uint32_t data_pins = 0x0fffu << 16;
    if (!set_switch_bits(0x406cu, data_pins, 0u) ||
        !set_switch_bits(0x4070u, data_pins, 0u) ||
        !set_switch_bits(0x4068u, data_pins, data_pins)) return false;

    /* Use switch-side DLLs in both directions. Do not add STM32 pad delay. */
    const uint32_t dll = (1u << 20) | 6u;
    if (!set_switch_bits(0x30064u, (1u << 20) | 7u, dll) ||
        !set_switch_bits(0x30068u, (1u << 20) | 7u, dll)) return false;

    const uint32_t gpiog = 0x56021800u;
    REG32(0x56028a5cu) = 1u << 6;
    (void)REG32(0x5602825cu);
    for (unsigned pin = 8u; pin <= 15u; ++pin) eth_pin(ETH_GPIOF, pin, 11u);
    eth_pin(gpiog, 3u, 11u);
    eth_pin(gpiog, 4u, 11u);
    return true;
}
#endif

#ifdef ETH_SFP_FORWARD
void sfp_link_shutdown(void);
bool sfp_cages_healthy(void);
#ifdef RAVEN_STANDALONE
bool sfp_cage_step(unsigned lane, uint32_t now);
#endif

#define OPT_LED_GPIO 0x4028u
#define OPT_LED_PINS ((1u << 14) | (1u << 13))

static void configure_optical_leds(void)
{
    /* D2000 cathode: GPIO14 / MAC_LED5. D2001: GPIO13 / MAC_LED6. */
    const uint32_t pins = OPT_LED_PINS;
    const uint32_t gpio_alt = 0x4068u;
    const uint32_t pad_cfg = 0x1004cu;
    const uint32_t saved_address = PROBE[FORWARD_LOG_WORD + 1u];
    const bool ok = set_switch_bits(pad_cfg + 4u * 13u, 3u, 1u) &&
                    set_switch_bits(pad_cfg + 4u * 14u, 3u, 1u) &&
                    set_switch_bits(gpio_alt + 4u, pins, 0u) &&
                    set_switch_bits(OPT_LED_GPIO + 0x10u, pins, pins) &&
                    set_switch_bits(gpio_alt, pins, 0u) &&
                    set_switch_bits(gpio_alt + 8u, pins, 0u) &&
                    set_switch_bits(OPT_LED_GPIO + 0x20u, pins, pins);
    ((volatile uint32_t *)0x34187600u)[28] = pins;
    ((volatile uint32_t *)0x34187600u)[27] = ok ? 1u : PROBE[FORWARD_LOG_WORD + 1u];
    PROBE[FORWARD_LOG_WORD + 1u] = saved_address;
}

#ifdef ETH_RAVEN_STAGE2
#ifdef RAVEN_FRER_WARNING
static bool raven_set_frer_tx_mask(uint32_t mask);
#endif

static bool raven_block_data(void)
{
    /* Optical ingress retains the DEV7 management path throughout. */
    const bool copper = set_switch_bits(SRC_MASK(RAVEN_COPPER_PORT), 0x3ffu,
#ifdef RAVEN_TELEMETRY
                                        1u << 7
#else
                                        0u
#endif
    );
    const bool sfp0 = set_switch_bits(SRC_MASK(5u), 0x3ffu, 1u << 7);
    const bool sfp1 = set_switch_bits(SRC_MASK(6u), 0x3ffu, 1u << 7);
#ifdef RAVEN_FRER_WARNING
    const bool split = raven_set_frer_tx_mask(0u);
    return copper && sfp0 && sfp1 && split;
#else
    return copper && sfp0 && sfp1;
#endif
}

static bool raven_lane_ready(const volatile uint32_t *optical,
                             const volatile uint32_t *management, unsigned lane)
{
    const uint32_t pcs = optical[33u + lane];
    const volatile uint32_t *const peer = management + 4u + 9u * lane;
    const uint32_t now = management[2];
    return (optical[31u + lane] & 15u) == 8u && pcs != UINT32_MAX &&
           (pcs & 0x11u) == 0x11u && peer[1] && peer[3] &&
           now - peer[4] <= 500u && now - peer[8] <= 500u &&
           (peer[5] & 63u) == 56u;
}

static bool raven_enable_data(unsigned lane)
{
    const unsigned port = 5u + lane;
#ifdef RAVEN_FRER_WARNING
    /* Either tagged copy can reach the recovery engine, regardless of TX selection. */
    return set_switch_bits(SRC_MASK(5u), 0x3ffu, RAVEN_COPPER_MASK | (1u << 7)) &&
           set_switch_bits(SRC_MASK(6u), 0x3ffu, RAVEN_COPPER_MASK | (1u << 7)) &&
           raven_set_frer_tx_mask(1u << port);
#else
    return
#ifndef RAVEN_STANDALONE
           configure_bench_vlan(1u, RAVEN_COPPER_MASK | (1u << port), false) &&
#endif
           set_switch_bits(SRC_MASK(port), 0x3ffu, RAVEN_COPPER_MASK | (1u << 7)) &&
           set_switch_bits(SRC_MASK(RAVEN_COPPER_PORT), 0x3ffu, 1u << port);
#endif
}

#ifdef RAVEN_STANDALONE
static bool raven_active_lane_healthy(const volatile uint32_t *optical,
                                      const volatile uint32_t *management, unsigned lane)
{
    const volatile uint32_t *const link = management + 4u + 9u * lane;
    const uint32_t pcs = optical[33u + lane];
    const bool local_up = (optical[31u + lane] & 15u) == 8u &&
                          pcs != UINT32_MAX && (pcs & 0x11u) == 0x11u;
    const bool peer_fresh = link[1] && management[2] - link[4] <= 750u;
#ifdef RAVEN_OPTICAL_FAILOVER
    /* Stale management is not evidence that the installed data path failed. */
    return local_up && (!peer_fresh || (link[5] & 63u) == 56u);
#else
    return local_up && peer_fresh && (link[5] & 63u) == 56u;
#endif
}

#ifdef RAVEN_OPTICAL_FAILOVER
#include "raven-dom.h"
#endif

static void raven_route_leds(volatile uint32_t *optical)
{
    if (optical[27] != 1u) return;
    volatile uint32_t *const management = (volatile uint32_t *)0x34187700u;
    const bool blink_on = (management[2] / 250u & 1u) == 0u;
    for (unsigned lane = 0; lane < 2u; ++lane) {
#ifdef RAVEN_FRER_WARNING
        const uint32_t active_route = management[RAVEN_FRER_TRIP_WORD] &&
            !management[RAVEN_FRER_SINGLE_WORD] ? management[32] : management[24];
        const bool active = active_route == lane + 2u;
        const uint32_t pcs = optical[33u + lane];
        const bool optical_up = (optical[31u + lane] & 15u) == 8u &&
            pcs != UINT32_MAX && (pcs & 0x11u) == 0x11u;
        const bool on = optical_up && (!active || blink_on);
#else
        const bool active = management[24] == lane + 2u;
#ifdef RAVEN_OPTICAL_FAILOVER
        const bool optical_up = raven_active_lane_healthy(optical, management, lane);
#else
        const uint32_t indicator = 1u << lane;
        const volatile uint32_t *const link = management + 4u + 9u * lane;
        if ((optical[31u + lane] & 15u) != 8u ||
            !link[1] || management[2] - link[4] > 1000u ||
            (link[5] & 15u) != 8u) {
            management[42] &= ~indicator;
        } else if (raven_lane_ready(optical, management, lane)) {
            management[42] |= indicator;
        }
        const bool optical_up = (management[42] & indicator) != 0u;
#endif
        const bool on = active ? raven_active_lane_healthy(optical, management, lane) && blink_on
                               : optical_up;
#endif
        const uint32_t pin = 1u << (14u - lane);
        const bool was_on = (optical[28] & pin) == 0u;
        if (on != was_on && core_write(OPT_LED_GPIO + (on ? 8u : 0u), pin)) {
            optical[28] ^= pin;
        }
    }
}
#endif

static void raven_automatic_route(const volatile uint32_t *optical,
                                  volatile uint32_t *management)
{
#ifdef RAVEN_STANDALONE
    if (management[26] == 4u) return;
    const uint32_t now = management[2];
    bool ready[2];
    uint32_t peer[2];
#ifdef RAVEN_OPTICAL_FAILOVER
    bool rx_trip[2];
    bool handoff_healthy[2];
#endif
    for (unsigned lane = 0; lane < 2u; ++lane) {
        ready[lane] = raven_lane_ready(optical, management, lane);
#ifdef RAVEN_OPTICAL_FAILOVER
        const volatile uint32_t *const link = management + 4u + 9u * lane;
        rx_trip[lane] = raven_local_rx_trip(lane, now) ||
                        (link[1] && now - link[4] <= 500u && (link[5] & RAVEN_PEER_RX_TRIP));
#ifdef RAVEN_FRER_WARNING
        const volatile uint32_t *const other = management + 4u + 9u * (lane ^ 1u);
        rx_trip[lane] = rx_trip[lane] || (other[1] && now - other[4] <= RAVEN_FRER_PEER_FRESH_MS &&
                                         (other[5] & RAVEN_PEER_OTHER_TRIP));
        const uint32_t pcs = optical[33u + lane];
        ready[lane] = (optical[31u + lane] & 15u) == 8u &&
            pcs != UINT32_MAX && (pcs & 0x11u) == 0x11u &&
            link[1] && link[3] && now - link[4] <= RAVEN_FRER_PEER_FRESH_MS &&
            now - link[8] <= RAVEN_FRER_PEER_FRESH_MS && (link[5] & 63u) == 56u;
#endif
        ready[lane] = ready[lane] && !rx_trip[lane];
        handoff_healthy[lane] = (link[5] & RAVEN_PEER_POWER_ENABLED) &&
            now - link[4] <= 500u && !rx_trip[lane] &&
            raven_active_lane_healthy(optical, management, lane);
#ifdef RAVEN_FRER_WARNING
        handoff_healthy[lane] = ready[lane] && (link[5] & RAVEN_PEER_FRER_READY);
#endif
#endif
        peer[lane] = ready[lane] ? management[9u + 9u * lane] & 0xc0u : 0u;
#ifdef RAVEN_OPTICAL_FAILOVER
        if (RAVEN_BOARD_ID == 2u && handoff_healthy[lane] &&
            (link[5] & 0xc0u) == 0x40u) peer[lane] = 0x40u;
#endif
    }

#ifdef RAVEN_FRER_WARNING
    if (RAVEN_FRER_SETUP != 3u) return;
#endif
    const uint32_t active = management[24];
    if (active >= 2u) {
        const unsigned lane = active - 2u;
        const volatile uint32_t *const link = management + 4u + 9u * lane;

        const bool peer_moved = RAVEN_BOARD_ID == 2u && peer[lane ^ 1u] == 0x40u;
#ifdef RAVEN_OPTICAL_FAILOVER
        const unsigned standby = lane ^ 1u;
        const bool power_switch = RAVEN_BOARD_ID == 1u && rx_trip[lane] && ready[standby] &&
            (management[9u + 9u * standby] & RAVEN_PEER_POWER_ENABLED);
#else
        const bool power_switch = false;
#endif
#ifdef RAVEN_RECEIVER_LED
        const bool receiver_request = RAVEN_BOARD_ID == 2u &&
            raven_local_rx_trip(lane, now) && handoff_healthy[standby] &&
            management[RAVEN_FRER_MASK_WORD] == RAVEN_FRER_FIBERS;
#else
        const bool receiver_request = false;
#endif
        if (raven_active_lane_healthy(optical, management, lane) &&
            !peer_moved && !power_switch && !receiver_request) {
            management[31] = 0u;
#ifdef RAVEN_FRER_WARNING
            const volatile uint32_t *const other = management + 4u + 9u * standby;
            /* After qualifying both paths, tolerate a brief heartbeat gap
               while retaining explicit peer fault and local PCS checks. */
            const bool replicating = management[RAVEN_FRER_MASK_WORD] == RAVEN_FRER_FIBERS;
            const uint32_t peer_warning_ms = replicating ? 3000u : RAVEN_FRER_PEER_FRESH_MS;
            const bool warning = (other[1] && now - other[4] <= peer_warning_ms &&
                                  (other[5] & RAVEN_PEER_OTHER_WARNING)) ||
                rx_trip[lane] || raven_local_rx_warning(lane, now) ||
                (link[1] && now - link[4] <= peer_warning_ms && (link[5] & RAVEN_PEER_RX_WARNING));
            const uint32_t standby_pcs = optical[33u + standby];
            const bool hold_standby = replicating && !rx_trip[standby] &&
                (optical[31u + standby] & 15u) == 8u && standby_pcs != UINT32_MAX &&
                (standby_pcs & 0x11u) == 0x11u &&
                other[1] && now - other[4] <= 3000u && (other[5] & 63u) == 56u;
            const bool standby_ready = (ready[standby] || hold_standby) &&
                (other[5] & RAVEN_PEER_FRER_READY);
            const uint32_t mask = warning && standby_ready ? RAVEN_FRER_FIBERS : 1u << (5u + lane);
            if (mask != management[RAVEN_FRER_MASK_WORD]) {
                if (raven_set_frer_tx_mask(mask))
                    management[RAVEN_FRER_MASK_WORD] = mask;
                else ++management[RAVEN_FRER_ERROR_WORD];
            }
#endif
            return;
        }

        /* Filter transient loss on the active lane before changing routes. */
        if (!management[31]) management[31] = now;
        const bool optical_fault = (optical[31u + lane] & 15u) != 8u ||
                                   (link[1] && now - link[4] <= 250u && (link[5] & 15u) != 8u);
        const uint32_t confirm_ms = (optical_fault || peer_moved) ? 25u : 150u;
        if (!power_switch && !peer_moved && !receiver_request && now - management[31] < confirm_ms) return;
        management[31] = 0u;
        management[27] = now;
        management[44] = power_switch ? 1u : (peer_moved ? 3u : 2u);
        management[45] = 0u; /* First replacement proposal. */
        management[46] = 0u; /* Matching peer confirmation. */
        management[47] = 0u; /* Destination for first proposal. */
        management[29] = 0u;
#ifdef RAVEN_FRER_WARNING
        management[RAVEN_FRER_TRIP_WORD] = 0u;
        management[RAVEN_FRER_SINGLE_WORD] = 0u;
        const bool keep_forwarding = management[RAVEN_FRER_MASK_WORD] == RAVEN_FRER_FIBERS &&
            ready[standby] && (management[9u + 9u * standby] & RAVEN_PEER_FRER_READY);
        if (keep_forwarding) {
            management[RAVEN_FRER_TRIP_WORD] = now;
            management[27] = 0u;
            management[29] = standby + 2u;
            management[24] = 1u; /* Coordination pending. The data masks stay open. */
            management[26] = 2u;
            if (RAVEN_BOARD_ID == 1u || receiver_request) management[43] = standby + 2u;
            return;
        }
        management[RAVEN_FRER_MASK_WORD] = 0u;
#endif
        const bool blocked = raven_block_data();
        management[24] = blocked ? 1u : 0u;
        management[26] = blocked ? 2u : 4u;
#ifdef RAVEN_OPTICAL_FAILOVER
        if (blocked && RAVEN_BOARD_ID == 1u && rx_trip[lane]) {
            management[43] = standby + 2u;
            management[29] = 0u;
        }
#endif
        return;
    }

#ifdef RAVEN_FRER_WARNING
    if (management[RAVEN_FRER_MASK_WORD] == RAVEN_FRER_FIBERS) {
        const unsigned standby = (management[32] - 2u) ^ 1u;
        if (!handoff_healthy[standby]) {
            const bool blocked = raven_block_data();
            management[RAVEN_FRER_MASK_WORD] = 0u;
            management[RAVEN_FRER_TRIP_WORD] = 0u;
            management[27] = now;
            management[24] = blocked ? 1u : 0u;
            management[26] = blocked ? 2u : 4u;
            if (!blocked) return;
        }
    }
#endif
    unsigned target = 0u;
    if (RAVEN_BOARD_ID == 1u) {
        /* RAVEN1 chooses and retains its proposal while that lane is healthy. */
        target = management[29];
#ifdef RAVEN_OPTICAL_FAILOVER
        const uint32_t committed = management[43];
        if (committed) {
            /* A qualified trip retires the old route for this handoff.
               Announce the target once qualified and keep that proposal through gaps. */
            if (!handoff_healthy[committed - 2u]) return;
            target = committed;
        } else
#endif
        if (target && !ready[target - 2u]) target = 0u;
        const uint32_t previous = management[32];
        /* Prefer the other lane after breaking an installed route. A quick
           recovery of the failed lane may serve as fallback if no alternate qualifies. */
        if (!target && previous && ready[(previous - 2u) ^ 1u]) {
            target = ((previous - 2u) ^ 1u) + 2u;
        } else if (!target && previous && ready[previous - 2u]) {
            target = previous;
        } else if (!target && ready[0]) {
            target = 2u;
        } else if (!target && ready[1]) {
            if (!management[30]) management[30] = now;
            const uint32_t grace_ms = (optical[31] & 4u) ? 100u : 400u;
            if (previous || now - management[30] >= grace_ms) target = 3u;
        } else if (!target) {
            management[30] = 0u;
        }
        if (target && !previous && !management[33]) {
            management[34] = now;
            management[35] = optical[31];
            management[36] = optical[33];
            management[37] = management[5]; /* SFP0 received heartbeat count. */
            management[38] = management[7]; /* SFP0 returned echo. */
            management[39] = management[9]; /* SFP0 peer flags. */
            management[40] = now - management[8];
            management[41] = now - management[12];
            management[33] = target;
        }
        management[29] = target;
        if (target && management[27] && !management[45]) {
            management[45] = now;
            management[47] = target;
        }
        if (!target) return;
#ifdef RAVEN_OPTICAL_FAILOVER
        if (committed) {
            const volatile uint32_t *const link = management + 4u + 9u * (target - 2u);
            /* Confirmation must follow our proposal. The proposal and response
               themselves prove the two directions of the already qualified lane. */
#ifdef RAVEN_RECEIVER_LED
            /* RAVEN2's proposal arrives on the destination lane and carries
               the trip on the opposite lane. RAVEN1 remains the commit owner. */
            const bool peer_requested = (link[5] & 0xc0u) == 0x40u &&
                (link[5] & RAVEN_PEER_OTHER_TRIP) && now - link[4] <= 500u;
            if (!peer_requested)
#endif
            if ((link[5] & 0xc0u) != 0x80u ||
                now - link[4] > now - management[45]) return;
        } else
#endif
        if (peer[target - 2u] != 0x80u) return;
        if (management[27]) management[46] = now;
    } else {
        /* Only acknowledge a proposal after the local route verifies. */
#ifdef RAVEN_RECEIVER_LED
        if (management[43]) {
            const unsigned lane = management[43] - 2u;
            if (peer[lane] != 0x80u) return;
            target = management[43];
        } else
#endif
        if (peer[0] == 0x40u) target = 2u;
        else if (peer[1] == 0x40u) target = 3u;
        else if (peer[0] == 0x80u) target = 2u;
        else if (peer[1] == 0x80u) target = 3u;
        if (!target) return;
    }

    if (raven_enable_data(target - 2u)) {
#ifdef RAVEN_FRER_WARNING
        management[RAVEN_FRER_MASK_WORD] = 1u << (target + 3u);
        if (management[RAVEN_FRER_TRIP_WORD]) management[RAVEN_FRER_SINGLE_WORD] = now;
#endif
        management[29] = target;
        management[24] = target;
        management[32] = target;
#ifdef RAVEN_OPTICAL_FAILOVER
        management[43] = 0u;
        if (RAVEN_BOARD_ID == 2u && management[49] == target) management[51] = now;
#endif
        management[28] = now;
        management[26] = 3u;
    } else {
        management[29] = 0u;
#ifdef RAVEN_FRER_WARNING
        management[RAVEN_FRER_MASK_WORD] = 0u;
        management[RAVEN_FRER_TRIP_WORD] = 0u;
        management[27] = now;
        ++management[RAVEN_FRER_ERROR_WORD];
#endif
        management[24] = raven_block_data() ? 1u : 0u;
        management[26] = 4u;
    }
#else
    const uint32_t state = management[26];
    if (state == 0u || state == 4u) return;
    const bool backup = raven_lane_ready(optical, management, 1u);
    const bool peer_blocked = backup && (management[4u + 9u + 5u] & 0xc0u) == 0xc0u;
    if (state == 1u && (!raven_lane_ready(optical, management, 0u) || peer_blocked)) {
        management[27] = management[2];
        const bool blocked = raven_block_data();
        management[24] = blocked ? 1u : 0u;
        management[26] = blocked ? 2u : 4u;
#ifdef RAVEN_OPTICAL_FAILOVER
        if (blocked && RAVEN_BOARD_ID == 1u && rx_trip[lane]) {
            management[43] = standby + 2u;
            management[29] = 0u;
        }
#endif
    } else if (state == 2u && peer_blocked) {
        if (raven_enable_data(1u)) {
            management[24] = 3u;
            management[28] = management[2];
            management[26] = 3u;
        } else {
            management[24] = raven_block_data() ? 1u : 0u;
            management[26] = 4u;
        }
    } else if (state == 3u && !peer_blocked) {
        management[24] = raven_block_data() ? 1u : 0u;
        management[26] = 4u;
    }
#endif
}

static void raven_manual_route(const volatile uint32_t *optical)
{
    volatile uint32_t *const management = (volatile uint32_t *)0x34187700u;
    const uint32_t request = management[23];
    if (!request) {
        raven_automatic_route(optical, management);
        return;
    }

    uint32_t result = 2u;
#ifdef RAVEN_STANDALONE
    /* The standalone peer protocol owns both route changes. */
    management[25] = 5u;
    management[23] = 0u;
    return;
#endif
    if (management[26]) {
        result = 5u;
    } else if (request == 4u) {
        if (management[24] == 2u && raven_lane_ready(optical, management, 0u) &&
            raven_lane_ready(optical, management, 1u)) {
            management[26] = 1u;
            result = 1u;
        } else {
            result = 4u;
        }
    } else if (request <= 3u && raven_block_data()) {
        management[24] = 1u;
        if (request == 1u) {
            result = 1u;
        } else {
            const unsigned lane = request - 2u;
            if (!raven_lane_ready(optical, management, lane)) {
                result = 3u;
            } else if (raven_enable_data(lane)) {
                management[24] = request;
                result = 1u;
            } else if (!raven_block_data()) {
                management[24] = 0u;
            }
        }
    } else {
        management[24] = 0u;
    }
    management[25] = result;
    __asm volatile ("dmb" ::: "memory");
    management[23] = 0u;
}
#endif

void eth_sfp_sample_activity(bool counters_due)
{
    if (PROBE[FORWARD_LOG_WORD] != 3u || FRAME_LOG[1] != 1u) return;
    volatile uint32_t *log = (volatile uint32_t *)0x34187600u;
#if defined(ETH_RAVEN_BRIDGE) && !defined(ETH_RAVEN_STAGE2)
    const unsigned lanes = 1u;
    /* Retry receiver alignment after the remote transmitter becomes available. */
    const bool optical_signal = !(REG32(0x56023c10u) & (1u << 2));
    if (optical_signal && (++log[30] % 8u) == 0u) {
        uint32_t pcs;
        if (read_switch_reg(0x4c068u, &pcs) && (pcs & 0x11u) != 0x11u &&
            set_switch_bits(0x30008u, 1u << 8, 1u << 8)) {
            eth_power_wait_after_spi_config();
            (void)set_switch_bits(0x30008u, 1u << 8, 0u);
        }
    }
#else
    const unsigned lanes = 2u;
#endif
    for (unsigned lane = 0; lane < lanes; ++lane) {
        uint32_t rx, tx;
        const bool ok = counters_due && select_counter_port(5u + lane) &&
                        read_switch_reg(SYS_COUNTER_BASE, &rx) &&
                        read_switch_reg(SYS_COUNTER_BASE + 4u * 0x80u, &tx);
        const unsigned rx_slot = 23u + 2u * lane;
#ifdef ETH_RAVEN_STAGE2
        const uint32_t pn = REG32(0x56023410u), pp = REG32(0x56023c10u);
        uint32_t pins = lane ? (((pp >> 12) & 1u) | ((pp >> 13) & 2u) |
                                     ((pn >> 9) & 4u) | ((pp >> 12) & 8u))
                                   : (((pn & 1u) << 3) | (pp & 7u));
        uint32_t status;
#if defined(RAVEN_FRER_SCRIPTED) && RAVEN_BOARD_ID == 2
        if (RAVEN_FRER_TEST == 6u + lane) pins |= 4u; /* Inject LOS into policy inputs only. */
#endif
        log[31u + lane] = pins;
#ifdef RAVEN_STANDALONE
        const bool cage_online = sfp_cage_step(lane, REG32(0x34187708u));
#else
        const bool cage_online = true;
#endif
        log[33u + lane] = cage_online && read_switch_reg(0x4c068u + 0x4000u * lane, &status)
                           ? status : UINT32_MAX;
#ifdef RAVEN_STANDALONE
        const uint32_t pcs = log[33u + lane];
        const bool needs_alignment = !(pins & 4u) && pcs != UINT32_MAX &&
                                     (pcs & 0x11u) != 0x11u;
        if (!needs_alignment) log[35u + lane] = 0u;
        const uint32_t active = REG32(0x34187760u);
        /* Try immediately on an unused lane, then at the original retry rate. */
        const unsigned first_retry = active == lane + 2u ? 23u : 0u;
        if (needs_alignment && log[35u + lane]++ % 24u == first_retry) {
#else
        if (!(pins & 4u) && log[33u + lane] != UINT32_MAX && (log[33u + lane] & 0x11u) != 0x11u &&
            (++log[35u + lane] % 8u) == 0u) {
#endif
            const uint32_t sd_cfg = 0x30008u + 32u * lane;
            if (set_switch_bits(sd_cfg, 1u << 8, 1u << 8)) {
                eth_power_wait_after_spi_config();
                (void)set_switch_bits(sd_cfg, 1u << 8, 0u);
            }
        }
#endif
        if (!counters_due) continue;
#ifndef RAVEN_STANDALONE
        const bool activity = ok && log[rx_slot] != UINT32_MAX &&
                              (log[rx_slot] != rx || log[rx_slot + 1u] != tx);
        if (log[27] == 1u) {
            uint32_t pcs;
            const uint32_t pin = 1u << (14u - lane);
            if (read_switch_reg(0x4c068u + 0x4000u * lane, &pcs)) {
                const bool was_off = (log[28] & pin) != 0u;
                const bool off = (pcs & 0x11u) != 0x11u || (activity && !was_off);
                if (off != was_off && core_write(OPT_LED_GPIO + (off ? 0u : 8u), pin))
                    log[28] ^= pin;
            }
        }
#endif
        log[rx_slot] = ok ? rx : UINT32_MAX;
        log[24u + 2u * lane] = ok ? tx : UINT32_MAX;
    }
#ifdef ETH_RAVEN_STAGE2
#if defined(RAVEN_FRER_TRIAL) && !defined(RAVEN_FRER_WARNING)
    if (REG32(0x34187924u) == 0u) raven_manual_route(log);
#else
    raven_manual_route(log);
#endif
#ifdef RAVEN_STANDALONE
    raven_route_leds(log);
#endif
#endif
}
#endif

#ifdef RAVEN_FRER_PROBE
/* Microchip BSP lan9645x_regs.h, ANA and QSYS target-relative offsets. */
#define FRER_STREAM_ACCESS (ANA_BASE + 23680u + 80u)
#define FRER_STREAM_INDEX (ANA_BASE + 23680u + 84u)
#define FRER_SPLIT_MASK (ANA_BASE + 23680u + 88u)
#define FRER_INPUT_MASK (ANA_BASE + 23680u + 92u)

struct frer_stream_row {
    uint32_t access, index, split, input;
};

static bool frer_stream_idle(void)
{
    for (unsigned attempt = 0; attempt < 16u; ++attempt) {
        uint32_t access;
        if (!read_switch_reg(FRER_STREAM_ACCESS, &access)) return false;
        if (!(access & 3u)) return true;
    }
    return false;
}

static bool frer_read_probe_row(unsigned isdx, struct frer_stream_row *row)
{
    if (!frer_stream_idle() || !core_write(FRER_STREAM_INDEX, (uint32_t)isdx << 16) ||
        !core_write(FRER_STREAM_ACCESS, 1u) || !frer_stream_idle() ||
        !read_switch_reg(FRER_STREAM_ACCESS, &row->access) ||
        !read_switch_reg(FRER_STREAM_INDEX, &row->index) ||
        !read_switch_reg(FRER_SPLIT_MASK, &row->split) ||
        !read_switch_reg(FRER_INPUT_MASK, &row->input)) return false;
    row->access &= 0x000ffffcu;
    row->index &= 1u;
    row->split &= 0x3ffu;
    row->input &= 0x3ffu;
    return true;
}

static bool frer_write_probe_row(unsigned isdx, const struct frer_stream_row *row)
{
    return frer_stream_idle() &&
           core_write(FRER_SPLIT_MASK, row->split) &&
           core_write(FRER_INPUT_MASK, row->input) &&
           core_write(FRER_STREAM_INDEX, ((uint32_t)isdx << 16) | row->index) &&
           core_write(FRER_STREAM_ACCESS, row->access | 2u) &&
           frer_stream_idle();
}

static bool frer_probe_row_matches(unsigned isdx, const struct frer_stream_row *wanted)
{
    struct frer_stream_row actual;
    return frer_read_probe_row(isdx, &actual) && actual.access == wanted->access &&
           actual.index == wanted->index && actual.split == wanted->split &&
           actual.input == wanted->input;
}

static unsigned frer_probe_recovery(uint32_t address, uint32_t mask,
                                    uint32_t enable, uint32_t probe)
{
    uint32_t previous, current;
    if (!read_switch_reg(address, &previous)) return 2u;
    if (previous & enable) return 4u;
    const uint32_t candidate = (previous & ~mask) | probe;
    const bool wrote = core_write(address, candidate) &&
                       read_switch_reg(address, &current) && (current & mask) == probe;
    const bool restored = core_write(address, previous) &&
                          read_switch_reg(address, &current) &&
                          (current & mask) == (previous & mask);
    if (!restored) return 3u;
    return wrote ? 1u : 2u;
}

static void raven_frer_probe(void)
{
    volatile uint32_t *const log = (volatile uint32_t *)0x341878d0u;
    const uint32_t qsys_base = 0x100000u;
    const uint32_t addresses[] = {
        ANA_BASE + 23680u + 80u, /* STREAMACCESS */
        ANA_BASE + 23680u + 84u, /* STREAMTIDX */
        ANA_BASE + 23680u + 88u, /* SPLIT_MASK */
        ANA_BASE + 27136u + 56u, /* AGENCTRL */
        qsys_base + 12736u + 4u, /* MISC_DROP_CFG */
        qsys_base + 12792u, /* FRER_CFG */
        qsys_base + 12800u, /* FRER_CFG_CMP[0] */
    };
    log[0] = 0u;
    uint32_t failures = 0u;
    for (unsigned i = 0; i < sizeof addresses / sizeof addresses[0]; ++i) {
        uint32_t value;
        if (read_switch_reg(addresses[i], &value)) {
            log[2u + i] = value;
        } else {
            log[2u + i] = UINT32_MAX;
            failures |= 1u << i;
        }
    }
    log[1] = failures;
    struct frer_stream_row previous;
    log[9] = 0u;
    log[10] = 0u;
    log[11] = 0u;
    if (!failures && frer_read_probe_row(127u, &previous)) {
        /* No classifier points to ISDX 127 in the SRAM preflight image. */
        if (!previous.access && !previous.index && !previous.split && !previous.input) {
            const struct frer_stream_row probe = { (0x1234u << 4) | 4u, 1u, 0x60u, 1u };
            log[9] = frer_write_probe_row(127u, &probe) && frer_probe_row_matches(127u, &probe) ? 1u : 2u;
            log[10] = frer_write_probe_row(127u, &previous) && frer_probe_row_matches(127u, &previous) ? 1u : 2u;
        } else {
            log[9] = 3u; /* Leave a populated entry untouched. */
        }
    }
    /* The per-stream enable and global recovery enable remain off. */
    const unsigned compound = failures ? 0u :
        frer_probe_recovery(qsys_base + 12800u + 4u * 127u, 0x001ffffdu,
                            1u, (1u << 19) | (3u << 14) | (1000u << 2));
    const unsigned member = failures ? 0u :
        frer_probe_recovery(qsys_base + 13312u + 4u * 255u, 0x07fffeffu,
                            1u << 7, (3u << 21) | (1000u << 9) | 127u);
    log[9] |= compound << 8;
    log[10] |= member << 8;
    log[11] = 0x53545232u;
    __asm volatile ("dmb" ::: "memory");
    log[0] = 0x46524552u;
}
#endif

#ifdef RAVEN_FRER_CLASSIFIER
/* Microchip BSP VCAP instance 1 (IS1), with the X1 DMAC/VID keyset. */
#define FRER_IS1_BASE 0x24000u
#define FRER_CLASS_LOG ((volatile uint32_t *)0x34187900u)
#define FRER_IS1_ROWS 256u
#define FRER_CLASS_ROW 0u
#ifdef RAVEN_TELEMETRY
#define TELEMETRY_CLASS_ROW 1u
#define RAVEN_HOST_CLASS_ROW 4u
#define TEL_DIAG ((volatile uint32_t *)0x34187930u)
#endif
#define FRER_PORT0_VCAP (ANA_BASE + 24576u + 12u)
#define FRER_PORT0_S1_LOOKUP0 (ANA_BASE + 24576u + 16u)

static bool frer_is1_idle(void)
{
    for (unsigned attempt = 0; attempt < 16u; ++attempt) {
        uint32_t control;
        if (!read_switch_reg(FRER_IS1_BASE, &control)) return false;
        if (!(control & 4u)) return true;
    }
    return false;
}

static bool frer_is1_command(unsigned row, uint32_t command, uint32_t options)
{
    return frer_is1_idle() &&
           core_write(FRER_IS1_BASE + 4u, 0u) &&
           core_write(FRER_IS1_BASE, (command << 22) | options | (row << 3) | 4u) &&
           frer_is1_idle();
}

static bool frer_classifier_check(uint32_t address, uint32_t expected)
{
    uint32_t actual = UINT32_MAX;
    FRER_CLASS_LOG[5] = address;
    FRER_CLASS_LOG[6] = expected;
    const bool ok = read_switch_reg_raw(address, &actual);
    FRER_CLASS_LOG[7] = actual;
    return ok && actual == expected;
}

static void frer_classifier_setup(unsigned port, unsigned isdx, unsigned row)
{
    FRER_CLASS_LOG[0] = 0u;
    FRER_CLASS_LOG[1] = 1u;
    FRER_CLASS_LOG[2] = 0u;
    FRER_CLASS_LOG[3] = 0u;
    for (unsigned i = 4u; i < 9u; ++i) FRER_CLASS_LOG[i] = 0u;
    FRER_CLASS_LOG[0] = 0x49533148u;

    const uint32_t port_vcap = FRER_PORT0_VCAP + 256u * port;
    const uint32_t lookup = FRER_PORT0_S1_LOOKUP0 + 256u * port;
    uint32_t port_cfg, width;
    if (!read_switch_reg(port_vcap, &port_cfg) ||
        !read_switch_reg(FRER_IS1_BASE + 928u, &width)) return;
    FRER_CLASS_LOG[3] = width;
    if (width != 96u || ((port_cfg & (1u << 14))
#ifdef RAVEN_TELEMETRY
        && !(port == RAVEN_COPPER_PORT && row == 1u)
#endif
        )) return;

    /* X1 typegroup bit, DMAC/VID type 2, lookup 0, untagged DEV0 ingress.
       Match the Mac bench NIC 00:05:1b:9a:3b:88. Hardware masks are inverted. */
    /* IS1 uses w32be ordering. Reverse network bytes, then place the
       leading two network bytes in the low 16 bits of the key field. */
#ifdef RAVEN_TELEMETRY
    const bool telemetry = port == RAVEN_COPPER_PORT && !isdx;
    const uint64_t destination = (UINT64_C(0x41564500) + 0x4du + RAVEN_BOARD_ID) << 16 | 0x0252u;
#else
    const uint64_t destination = UINT64_C(0x1b9a3b880005);
#endif
    const uint32_t key_flags = port != RAVEN_COPPER_PORT ? (3u << 15) | (10u << 19) : 0u;
    const uint32_t key[] = { 5u | key_flags, (uint32_t)(destination << 3), (uint32_t)(destination >> 29) };
#ifdef RAVEN_FRER_TRIAL
    /* Isolated bench: match untagged DEV0 traffic on send and only VLAN 10
       R-tagged traffic on the two optical ingress ports on receive. */
    const uint32_t care[] = {
        (0x0001ffffu & ~(1u << (5u + port))) | (port != RAVEN_COPPER_PORT ? 0xfffu << 19 : 0u),
#ifdef RAVEN_TELEMETRY
        telemetry ? 0xfffffff8u : 0u, telemetry ? 0x0007ffffu : 0u,
#else
        0u, 0u,
#endif
    };
#elif defined(RAVEN_FRER_ANY_MAC)
    const uint32_t care[] = { 0x0001ffdfu, 0u, 0u };
#else
    const uint32_t care[] = { (0x0001ffffu & ~(1u << (5u + port))) | (port != RAVEN_COPPER_PORT ? 0xfffu << 19 : 0u), 0xfffffff8u, 0x0007ffffu };
#endif
    uint32_t action[] = { (1u << 30) | ((isdx & 1u) << 31), isdx >> 1, 0u, 0u };
#ifdef RAVEN_FRER_TRIAL
#ifdef RAVEN_TELEMETRY
    if (telemetry) {
        action[0] = 0u;
        action[1] = (1u << 6) | (100u << 7);
    } else
#endif
    if (port == RAVEN_COPPER_PORT) action[1] |= (1u << 6) | (10u << 7); /* Classify into FRER VLAN 10. */
#endif
    if (!set_switch_bits(FRER_IS1_BASE + 912u, 15u, 0u) ||
        !set_switch_bits(FRER_IS1_BASE + 916u, 7u, 1u)) return;
    FRER_CLASS_LOG[1] = 2u;
    FRER_CLASS_LOG[4] = 6u;
    /* Follow the BSP core initialization before loading a rule. Only clear
       the isolated SRAM test switch if every IS1 ingress enable is off. */
    if (!row) for (unsigned port = 0u; port < 10u; ++port) {
        uint32_t ingress;
        FRER_CLASS_LOG[5] = FRER_PORT0_VCAP + 256u * port;
        if (!read_switch_reg(FRER_CLASS_LOG[5], &ingress)) return;
        FRER_CLASS_LOG[7] = ingress;
        if (ingress & (1u << 14)) return;
    }
    FRER_CLASS_LOG[5] = FRER_IS1_BASE;
    if (!row && (!frer_is1_idle() ||
        !core_write(FRER_IS1_BASE + 4u, FRER_IS1_ROWS - 1u) ||
        !core_write(FRER_IS1_BASE, (4u << 22) | 2u | 4u) ||
        !frer_is1_idle())) return;
    FRER_CLASS_LOG[7] = 0u;
    for (unsigned i = 0; i < 3u; ++i) {
        FRER_CLASS_LOG[4] = 1u;
        FRER_CLASS_LOG[5] = FRER_IS1_BASE + 8u + 4u * i;
        if (!core_write(FRER_CLASS_LOG[5], (key[i] & care[i]))) return;
        FRER_CLASS_LOG[5] = FRER_IS1_BASE + 264u + 4u * i;
        if (!core_write(FRER_CLASS_LOG[5], ~care[i])) return;
    }
    for (unsigned i = 0; i < 4u; ++i) {
        FRER_CLASS_LOG[5] = FRER_IS1_BASE + 520u + 4u * i;
        if (!core_write(FRER_CLASS_LOG[5], action[i])) return;
    }
    /* Distinguish direct SPI cache readback from TCAM row readback. */
    FRER_CLASS_LOG[4] = 7u;
    for (unsigned i = 0; i < 3u; ++i) {
        if (!frer_classifier_check(FRER_IS1_BASE + 8u + 4u * i, key[i] & care[i]) ||
            !frer_classifier_check(FRER_IS1_BASE + 264u + 4u * i, ~care[i])) return;
    }
    FRER_CLASS_LOG[5] = FRER_IS1_BASE + 776u;
    if (!core_write(FRER_CLASS_LOG[5], 0u)) return;
    FRER_CLASS_LOG[5] = FRER_IS1_BASE;
    FRER_CLASS_LOG[4] = 2u;
    if (!frer_is1_command(row, 0u, 0u)) return;
    FRER_CLASS_LOG[4] = 3u;
    if (!frer_is1_command(row, 1u, 0u)) return;
    FRER_CLASS_LOG[4] = 4u;
    for (unsigned i = 0; i < 3u; ++i) {
        if (!frer_classifier_check(FRER_IS1_BASE + 8u + 4u * i, key[i] & care[i]) ||
            !frer_classifier_check(FRER_IS1_BASE + 264u + 4u * i, ~care[i])) return;
    }
    FRER_CLASS_LOG[4] = 5u;
    for (unsigned i = 0; i < 4u; ++i) {
        if (!frer_classifier_check(FRER_IS1_BASE + 520u + 4u * i, action[i])) return;
    }
    FRER_CLASS_LOG[1] = 3u;
#ifdef RAVEN_FRER_TRIAL
    const uint32_t selector_mask = (7u << 3) | 7u;
    const uint32_t selector = (4u << 3) | 3u; /* IPv4 plus non-IP, including ARP. */
#else
    const uint32_t selector_mask = (7u << 3) | (port != RAVEN_COPPER_PORT ? 7u : 0u);
    const uint32_t selector = (4u << 3) | (port != RAVEN_COPPER_PORT ? 3u : 0u);
#endif
    if (!set_switch_bits(lookup, selector_mask, selector) ||
        !set_switch_bits(port_vcap, 1u << 14, 1u << 14)) return;
    FRER_CLASS_LOG[1] = 4u;
}

static void frer_classifier_sample(void)
{
    uint32_t count;
#ifdef RAVEN_TELEMETRY
    if (TEL_DIAG[1] >= 3u && frer_is1_command(TELEMETRY_CLASS_ROW, 1u, (1u << 21) | (1u << 20)) &&
        read_switch_reg(FRER_IS1_BASE + 776u, &count)) TEL_DIAG[2] = count;
#endif
    if (FRER_CLASS_LOG[1] == 4u &&
        frer_is1_command(FRER_CLASS_ROW, 1u, (1u << 21) | (1u << 20)) &&
        read_switch_reg(FRER_IS1_BASE + 776u, &count)) FRER_CLASS_LOG[2] = count;
#ifdef RAVEN_FRER_TRIAL
    const unsigned tx_stream = 3u;
#else
    const unsigned tx_stream = 1u;
#endif
    if (FRER_CLASS_LOG[1] == 4u && select_counter_port(tx_stream) &&
        read_switch_reg(SYS_COUNTER_BASE + 4u * 0x281u, &count)) FRER_CLASS_LOG[8] = count;
}
#endif

#ifdef RAVEN_FRER_TRIAL
#define FRER_QSYS_BASE 0x100000u
#define FRER_TRIAL_STATUS FRER_CLASS_LOG[9]

static bool frer_trial_stream(unsigned isdx, uint32_t flags, uint32_t split, uint32_t input)
{
    const struct frer_stream_row row = { flags, split != 0u, split, input };
    return frer_write_probe_row(isdx, &row) && frer_probe_row_matches(isdx, &row);
}

#ifdef RAVEN_FRER_WARNING
static bool raven_set_frer_tx_mask(uint32_t mask)
{
    struct frer_stream_row row;
    if (!set_switch_bits(SRC_MASK(RAVEN_COPPER_PORT), 0x3ffu,
#ifdef RAVEN_TELEMETRY
                         mask | (1u << 7)
#else
                         mask
#endif
                         ) ||
        !frer_read_probe_row(3u, &row)) return false;
    if (row.split == mask && row.index == (mask != 0u)) return true;

    /* Preserve the running sequence value carried in the stream row. */
    row.split = mask;
    row.index = mask != 0u;
    if (!frer_write_probe_row(3u, &row) || !frer_read_probe_row(3u, &row)) return false;
    /* The sequence can advance while traffic is flowing. Verify the mask and enable. */
    return row.split == mask && row.index == (mask != 0u);
}
#endif

static bool frer_trial_parser(unsigned port)
{
    return set_switch_bits(ANA_BASE + 27136u + 148u + 4u * port, 1u << 3, 1u << 3) &&
           set_switch_bits(DEV_BASE(port) + 4u, 1u << 6, 1u << 6) &&
           set_switch_bits(QSYS_PORT_MODE(port), 1u << 3, 1u << 3);
}

static bool frer_trial_member(unsigned isdx, unsigned member, unsigned ingress)
{
    const uint32_t map = FRER_QSYS_BASE + 32768u + 32u * isdx;
    if (!frer_trial_stream(isdx, 8u, 0u, 1u << ingress) ||
        !set_switch_bits(map, 255u, member)) return false;
    for (unsigned i = 0u; i < 4u; ++i) {
        const uint32_t egress = i == 0u ? RAVEN_COPPER_PORT : 15u;
        if (!set_switch_bits(map + 4u + 4u * i, 15u, egress)) return false;
    }
#if defined(RAVEN_TELEMETRY) && !defined(RAVEN_FRER_SCRIPTED)
    if (!set_switch_bits(map + 8u, 15u, 7u) ||
        !core_write(FRER_QSYS_BASE + 13312u + 4u * (member + 1u),
                    (1u << 21) | (1000u << 9) | (1u << 8) | (1u << 7) | 5u)) return false;
#endif
    /* Keep RJ45 and STM32 sequence recovery histories independent. */
    const uint32_t config = FRER_QSYS_BASE + 13312u + 4u * member;
    return core_write(config, (1u << 21) | (1000u << 9) | (1u << 8) | (1u << 7) | 4u) &&
           set_switch_bits(config, (1u << 7) | 127u, (1u << 7) | 4u);
}

static void raven_frer_trial_setup(void)
{
    const uint32_t fibers = (1u << 5) | (1u << 6);
#ifdef RAVEN_TELEMETRY
    for (unsigned i = 0; i < 9u; ++i) TEL_DIAG[i] = 0u;
    TEL_DIAG[0] = 0x52544c31u;
    TEL_DIAG[1] = 1u;
#endif
    FRER_CLASS_LOG[0] = 0x49533148u;
    FRER_CLASS_LOG[1] = 0u;
    FRER_TRIAL_STATUS = 1u;
    FRER_CLASS_LOG[10] = FRER_CLASS_LOG[11] = 0u;
    uint32_t data_members = RAVEN_COPPER_MASK | fibers;
#if defined(RAVEN_TELEMETRY) && !defined(RAVEN_FRER_SCRIPTED)
    data_members |= 1u << 7;
#endif
    if (!configure_bench_vlan(10u, data_members, false) ||
        !frer_trial_parser(RAVEN_COPPER_PORT) || !frer_trial_parser(5u) || !frer_trial_parser(6u)) return;
    FRER_TRIAL_STATUS = 2u;
    const uint32_t compound = FRER_QSYS_BASE + 12800u + 4u * 4u;
#ifdef RAVEN_FRER_WARNING
    const uint32_t initial_split = 0u;
#else
    const uint32_t initial_split = fibers;
#endif
    uint32_t transmit_members = RAVEN_COPPER_MASK;
#if defined(RAVEN_TELEMETRY) && !defined(RAVEN_FRER_SCRIPTED)
    transmit_members |= 1u << 7;
    if (!frer_trial_parser(7u) ||
        !core_write(compound + 4u, (1u << 19) | (31u << 14) | (1000u << 2) | 3u) ||
        !set_switch_bits(compound + 4u, 1u, 1u)) return;
#endif
    if (!frer_trial_stream(3u, 4u, initial_split, transmit_members) ||
        !set_switch_bits(ANA_BASE + 27136u + 56u, 1u << 24, 1u << 24) ||
        !set_switch_bits(FRER_QSYS_BASE + 12792u, 0xffffu << 8, 61u << 8) ||
        !core_write(compound, (1u << 19) | (31u << 14) | (1000u << 2) | 3u) ||
        !set_switch_bits(compound, 1u, 1u) ||
        !frer_trial_member(1u, 3u, 5u) ||
#if defined(RAVEN_TELEMETRY) && !defined(RAVEN_FRER_SCRIPTED)
        !frer_trial_member(2u, 5u, 6u) ||
#else
        !frer_trial_member(2u, 4u, 6u) ||
#endif
        false ||
        !set_switch_bits(FRER_QSYS_BASE + 12740u, 1u, 1u)) return;

#ifdef RAVEN_TELEMETRY
    if (!configure_bench_vlan(100u, RAVEN_COPPER_MASK | (1u << 7), false) ||
        !set_switch_bits(SRC_MASK(7u), RAVEN_COPPER_MASK, RAVEN_COPPER_MASK) ||
        !set_switch_bits(SRC_MASK(RAVEN_COPPER_PORT), 1u << 7, 1u << 7)) return;
    TEL_DIAG[1] = 2u;
#endif
    frer_classifier_setup(RAVEN_COPPER_PORT, 3u, FRER_CLASS_ROW);
    if (FRER_CLASS_LOG[1] != 4u) return;
#ifdef RAVEN_TELEMETRY
    frer_classifier_setup(RAVEN_COPPER_PORT, 0u, TELEMETRY_CLASS_ROW);
    if (FRER_CLASS_LOG[1] != 4u) return;
#endif
    frer_classifier_setup(5u, 1u, 
#ifdef RAVEN_TELEMETRY
                          3u
#else
                          1u
#endif
    );
    if (FRER_CLASS_LOG[1] != 4u) return;
    frer_classifier_setup(6u, 2u, 2u);
    if (FRER_CLASS_LOG[1] != 4u) return;

#ifndef RAVEN_FRER_WARNING
    /* No optical port forwards to another optical port. */
    if (!set_switch_bits(SRC_MASK(5u), 0x3ffu, RAVEN_COPPER_MASK | (1u << 7)) ||
        !set_switch_bits(SRC_MASK(6u), 0x3ffu, RAVEN_COPPER_MASK | (1u << 7)) ||
        !set_switch_bits(SRC_MASK(RAVEN_COPPER_PORT), 0x3ffu, fibers)) return;
#endif
#ifdef RAVEN_TELEMETRY
#ifndef RAVEN_FRER_SCRIPTED
    frer_classifier_setup(7u, 3u, RAVEN_HOST_CLASS_ROW);
    if (FRER_CLASS_LOG[1] != 4u) return;
#endif
    TEL_DIAG[1] = 3u;
#endif
    FRER_TRIAL_STATUS = 3u;
}

static void frer_trial_sample(void)
{
    uint32_t count;
    if (FRER_TRIAL_STATUS == 3u) {
        const uint32_t stats = FRER_QSYS_BASE + 36864u + 32u * 4u;
        if (read_switch_reg(stats + 8u, &count)) FRER_CLASS_LOG[10] = count;
        if (read_switch_reg(stats + 12u, &count)) FRER_CLASS_LOG[11] = count;
    }
}
#endif

static void forward_sample(void)
{
    PROBE[FORWARD_CONFIG_WORD + 9u] = 0x564c414eu; /* VLAN telemetry layout marker. */
#ifdef ETH_SFP_FORWARD
    if (FRAME_LOG[1] == 9u || FRAME_LOG[1] == 10u ||
        PROBE[FORWARD_LOG_WORD] >= 4u) return;
#ifndef RAVEN_STANDALONE
    if (!sfp_cages_healthy()) {
        sfp_link_shutdown();
        (void)core_write(OPT_LED_GPIO, OPT_LED_PINS);
        FRAME_LOG[1] = 10u;
        return;
    }
#endif
#endif
    const uint32_t state = PROBE[FORWARD_LOG_WORD];
    if (state == 3u) {
#ifdef RAVEN_FRER_CLASSIFIER
        frer_classifier_sample();
#ifdef RAVEN_FRER_TRIAL
        frer_trial_sample();
#endif
#endif
#ifdef ETH_RGMII_IPERF
        return; /* Keep SPI counter traffic out of the timed data path. */
#else
        sample_forward_counters();
#ifdef ETH_RGMII_FRAME
        const unsigned first = FORWARD_STATS_WORD + 1u;
        if (PROBE[FORWARD_STATS_WORD] != 0x80000000u) {
            FRAME_LOG[9] = PROBE[first];
            FRAME_LOG[10] = PROBE[first + 2u];
            FRAME_LOG[11] = PROBE[first + 6u];
            FRAME_LOG[12] = PROBE[first + 8u];
            FRAME_LOG[13] = PROBE[first + 10u];
        }
#endif
        return;
#endif
    }
    if (state == 4u || state == 5u) return;
#ifdef RAVEN_COPPER_AUTO
    if (raven_copper_port > 1u) {
        const uint32_t copper_gmii = 3u << 1;
        if (!set_switch_bits(HSIO_HW_CFG, copper_gmii, copper_gmii) ||
            !set_switch_bits(CUPHY_PORT_CFG(0u), 1u, 1u) ||
            !set_switch_bits(CUPHY_PORT_CFG(1u), 1u, 1u)) return;
        /* The board uses PHY addresses 1 and 2 for DEV0 and DEV1. Read BMSR
           twice because link status can be latched low. */
        for (unsigned port = 0; port < 2u; ++port) {
            uint32_t status;
            if (phy_read(port + 1u, 1u, &status) && phy_read(port + 1u, 1u, &status) &&
                status != 0xffffu && (status & 0x24u) == 0x24u) {
                raven_copper_port = port;
                break;
            }
        }
        if (raven_copper_port > 1u) {
            PROBE[FORWARD_LOG_WORD] = 1u;
            return;
        }
    }
#endif
#ifndef ETH_RAVEN_STAGE2
    for (unsigned phy = 1; phy <= (BENCH_PEER_PORT == 7u ? 1u : 2u); ++phy) {
        uint32_t status, local, peer;
        if (!phy_read(phy, 1, &status) || !phy_read(phy, 1, &status) ||
            (status & 0x24u) != 0x24u) {
            PROBE[FORWARD_LOG_WORD] = 1u;
            return;
        }
        if (!phy_read(phy, 9, &local) || !phy_read(phy, 10, &peer) ||
            !(local & (1u << 9)) || !(peer & (1u << 11))) {
            PROBE[FORWARD_LOG_WORD] = 2u;
            return;
        }
    }
#endif
    if (!verify_counter_windows()) {
        PROBE[FORWARD_LOG_WORD] = 5u;
#ifdef ETH_RGMII_FRAME
        FRAME_LOG[1] = 6u;
#ifdef ETH_SFP_FORWARD
        sfp_link_shutdown();
#endif
#endif
        return;
    }
#ifdef ETH_RGMII_FRAME
    const bool configured = configure_rgmii_data() && setup_forwarding();
    if (configured) {
#ifdef ETH_SFP_FORWARD
        configure_rj45_leds();
        ((volatile uint32_t *)0x34187600u)[29] = PROBE[FORWARD_LED_WORD];
        configure_optical_leds();
#endif
#ifdef RAVEN_FRER_PROBE
        raven_frer_probe();
#ifdef RAVEN_FRER_CLASSIFIER
#ifdef RAVEN_FRER_TRIAL
        raven_frer_trial_setup();
#else
        FRER_CLASS_LOG[9] = 0u;
        frer_classifier_setup(RAVEN_COPPER_PORT, 1u, FRER_CLASS_ROW);
#endif
#else
        REG32(0x34187900u) = 0u;
#endif
#else
#ifdef ETH_RAVEN_STAGE2
        REG32(0x341878d0u) = 0u;
        REG32(0x34187900u) = 0u;
#endif
#endif
        (void)eth_rgmii_frame_start();
    }
    else {
        FRAME_LOG[14] = PROBE[FORWARD_LOG_WORD + 1u];
        FRAME_LOG[1] = 5u;
#ifdef ETH_SFP_FORWARD
        sfp_link_shutdown();
#endif
    }
#else
    const bool configured = setup_forwarding();
    if (configured) configure_rj45_leds();
#endif
    __asm volatile ("dmb" ::: "memory");
    PROBE[FORWARD_LOG_WORD] = configured ? 3u : 4u;
}
#endif

#ifdef ETH_SPI_PORT0
void eth_spi_port0_sample(void)
{
#ifdef ETH_RGMII_UDP
    /* Defer synchronous switch telemetry during the timed TX window. */
    if (FRAME_LOG[20] == 1u) return;
#endif
    if (PROBE[1] != 16u || PROBE[PORT0_LOG_WORD] == 5u) return;
    PROBE[PORT0_LOG_WORD + 5u]++;
    PROBE[PORT0_LOG_WORD + 1u] = 0;
    PROBE[PORT0_LOG_WORD + 2u] = 0;
    uint32_t id1 = 0, id2 = 0, first = 0, current = 0;
    unsigned result = 1;
    if (!phy_read(ETH_SPI_PHY_ADDRESS, 2, &id1) || !phy_read(ETH_SPI_PHY_ADDRESS, 3, &id2)) {
        result = 2;
    } else if ((id1 == 0 && id2 == 0) || (id1 == 0xffffu && id2 == 0xffffu)) {
        result = 3;
    } else if (!phy_read(ETH_SPI_PHY_ADDRESS, 1, &first) || !phy_read(ETH_SPI_PHY_ADDRESS, 1, &current)) {
        result = 4;
    }
    PROBE[PORT0_LOG_WORD + 1u] = (id1 << 16) | id2;
    PROBE[PORT0_LOG_WORD + 2u] = (first << 16) | current;
    PROBE[PORT0_LOG_WORD] = result;
    __asm volatile ("dmb" ::: "memory");
    PROBE[PORT0_LOG_WORD + 5u]++;
#ifdef ETH_SPI_FORWARD
    forward_sample();
#endif
}
#endif

#ifdef ETH_SFP_LINK
#define SFP_LINK_LOG ((volatile uint32_t *)0x34187600u)
void sfp_link_test(bool (*read)(uint32_t, uint32_t *), bool (*write)(uint32_t, uint32_t, uint32_t));
#endif

#ifdef ETH_SFP1_PEER
void sfp_link_shutdown(void);

void eth_sfp1_peer_sample(uint32_t now)
{
    if (SFP_LINK_LOG[1] != 2u) return;
    const uint32_t pp = REG32(0x56023c10u);
    const uint32_t pn = REG32(0x56023410u);
    const uint32_t pins = ((pp >> 12) & 1u) | ((pp >> 13) & 2u) |
                          ((pn >> 9) & 4u) | ((pp >> 12) & 8u);
    SFP_LINK_LOG[6] = pins;
    if ((pins & 0x0bu) != 8u) {
        sfp_link_shutdown();
        SFP_LINK_LOG[1] = (pins & 8u) ? 7u : 6u;
        return;
    }
    uint32_t pcs;
    if (!read_switch_reg(0x50068u, &pcs)) {
        SFP_LINK_LOG[5] = UINT32_MAX;
        return;
    }
    SFP_LINK_LOG[5] = pcs;
    uint32_t serdes;
    SFP_LINK_LOG[7] = read_switch_reg(0x30034u, &serdes) ? serdes : UINT32_MAX;
    if (now - SFP_LINK_LOG[8] >= 500u && !(pins & 4u) && (pcs & 0x11u) != 0x11u) {
        SFP_LINK_LOG[8] = now;
        if (set_switch_bits(0x30028u, 1u << 8, 1u << 8)) {
            eth_power_wait_after_spi_config();
            if (!set_switch_bits(0x30028u, 1u << 8, 0u)) {
                sfp_link_shutdown();
                SFP_LINK_LOG[1] = 9u;
            }
        }
    }
}
#endif

void eth_spi_probe_reset_log(void)
{
    for (unsigned i = 1; i < PROBE_WORDS; ++i) PROBE[i] = 0;
    PROBE[0] = PROBE_MAGIC;
#ifdef ETH_SFP_LINK
    for (unsigned i = 1u; i < 37u; ++i) SFP_LINK_LOG[i] = 0u;
    SFP_LINK_LOG[0] = 0x53464c4bu;
#endif
#ifdef ETH_RGMII_FRAME
    eth_rgmii_frame_reset();
#endif
#ifdef ETH_RGMII_CLOCK
    RGMII_LOG[0] = RGMII_MAGIC;
    for (unsigned i = 1u; i < 7u; ++i) RGMII_LOG[i] = 0u;
#endif
}

void eth_spi_probe(void)
{
    const unsigned init_error = spi_init();
    if (init_error != 0u) {
        __asm volatile ("dmb" ::: "memory");
        PROBE[1] = init_error;
#ifdef ETH_SFP_LINK
        SFP_LINK_LOG[1] = 10u;
#endif
        return;
    }
#ifdef ETH_SPI_READ_ONLY
    uint8_t rx[STATUS_FRAME_BYTES];
    const bool ok = read_status_frame(rx);
    unsigned result = 3u;
    if (ok) {
        log_raw_frame(rx);
#ifdef ETH_SPI_PROOF
        result = read_proof(rx);
#ifdef ETH_SPI_WRITE_PROOF
        if (result == 12u) result = verify_padding_write();
#endif
#ifdef ETH_SPI_CORE_INIT
        if (result == 12u) result = initialize_switch_core();
#endif
#else
        PROBE[2] = status_payload(rx);
        result = 8u;
#endif
    }
    __asm volatile ("dmb" ::: "memory");
    PROBE[1] = result;
#ifdef ETH_RGMII_CLOCK
    RGMII_LOG[2] = result;
    const unsigned clocks = result == 16u ? setup_rgmii_clocks() : 11u;
    __asm volatile ("dmb" ::: "memory");
    RGMII_LOG[1] = clocks;
#endif
#ifdef ETH_SFP_LINK
#ifdef ETH_SFP_FORWARD
    if (result == 16u && clocks == 1u) sfp_link_test(read_switch_reg, set_switch_bits);
    if (SFP_LINK_LOG[1] != 2u) {
        FRAME_LOG[1] = 9u;
        return;
    }
#else
    if (result == 16u) sfp_link_test(read_switch_reg, set_switch_bits);
    else SFP_LINK_LOG[1] = 10u;
#endif
#endif
#ifdef ETH_SPI_PORT0
    if (result == 16u) release_copper_phy_reset();
#endif
#elif defined(ETH_SPI_DRIVER_INIT)
    static const uint8_t order[] = {0x80, 0x10, 0x07, 0, 0, 0, 0};
    static const uint8_t padding[] = {0x80, 0x10, 0x08, 15, 0, 0, 0};
    uint8_t rx[STATUS_FRAME_BYTES];
    unsigned result;
    if (!transfer(order, rx, sizeof(order))) {
        result = 2u;
    } else if (!transfer(padding, rx, sizeof(padding))) {
        result = 11u;
    } else {
        eth_power_wait_after_spi_config();
        if (!read_status_frame(rx)) {
            result = 3u;
        } else {
            log_raw_frame(rx);
            const uint32_t status = (uint32_t)rx[18] | ((uint32_t)rx[19] << 8) |
                                    ((uint32_t)rx[20] << 16) | ((uint32_t)rx[21] << 24);
            PROBE[2] = status;
            /* Require 15 padding bytes and a clear IF_STAT bit. */
            result = (status & 0x1000fu) == 15u ? 9u : 10u;
        }
    }
    __asm volatile ("dmb" ::: "memory");
    PROBE[1] = result;
#else
    /* IF_CTRL at 0x401C: select big-endian, MSB-first data. */
    const uint8_t tx[] = {0x80, 0x10, 0x07, 0x81, 0x81, 0x81, 0x81};
    uint8_t rx[sizeof(tx)];
    uint32_t first = 0, second = 0;
    unsigned result;
    if (!transfer(tx, rx, sizeof(tx))) {
        result = 2;
    } else if (!read_status(&first) || !read_status(&second)) {
        result = 3;
    } else {
        result = first == 0x0fu && second == first ? 1u : 4u;
    }
    if (first == UINT32_MAX && second == UINT32_MAX) {
        /* Check whether the line follows a weak pull while the host clocks a read. */
        const uint32_t mask = 3u << (2u * 13u);
        uint32_t pull = REG32(GPIOE + 0x0cu);
        REG32(GPIOE + 0x0cu) = (pull & ~mask) | (2u << (2u * 13u));
        uint32_t biased = 0;
        const bool biased_ok = read_status(&biased);
        REG32(GPIOE + 0x0cu) = pull;
        PROBE[12] = biased_ok ? 1u : 2u;
        PROBE[13] = biased;
    }
    PROBE[2] = first;
    PROBE[3] = second;
    __asm volatile ("dmb" ::: "memory");
    PROBE[1] = result;
#endif
}
