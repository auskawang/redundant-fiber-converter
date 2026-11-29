#include <stdbool.h>
#include <stdint.h>

#define BIT(n) (1u << (n))
#define REG(a) (*(volatile uint32_t *)(a))
#define GPIOG 0x56021800u
#define GPION 0x56023400u
#define GPIOP 0x56023c00u
#define SVMCR3 REG(0x5602483cu)
#define LOG ((volatile uint32_t *)0x34187600u)
#define SD_RESET (BIT(18) | BIT(8))
/* DEV:PCS1G_CFG_STATUS starts at byte 64. The BSP's 68 is the group width. */
#define PCS_CFG 0x40u
#define PCS_MODE_CFG 0x44u
#define PCS_SD_CFG 0x48u
#define PCS_ANEG_CFG 0x4cu
#define PCS_LB_CFG 0x54u
#define PCS_LINK_STATUS 0x68u
#define DEV_BASE(lane) (0x4c000u + 0x4000u * (lane))
#define SD_LOCKS (BIT(6) | BIT(5) | BIT(2) | BIT(0))

typedef bool (*read_reg)(uint32_t, uint32_t *);
typedef bool (*write_reg)(uint32_t, uint32_t, uint32_t);

void eth_power_wait_after_spi_config(void);

static void pin_input(uint32_t port, unsigned pin)
{
    const uint32_t mask = 3u << (2u * pin);
    REG(port + 12u) &= ~mask;
    REG(port) &= ~mask;
}

static void pin_output(uint32_t port, unsigned pin, bool open_drain)
{
    pin_input(port, pin);
    REG(port + 4u) = (REG(port + 4u) & ~BIT(pin)) | (open_drain ? BIT(pin) : 0u);
    REG(port) |= BIT(2u * pin);
}

static void transmitters(bool on)
{
#ifdef ETH_SFP1_PEER
    REG(GPIOG + 24u) = BIT(11);
#else
    REG(GPIOG + 24u) = BIT(11u + (on ? 16u : 0u));
#endif
#if !defined(ETH_RAVEN_BRIDGE) || defined(ETH_RAVEN_STAGE2)
    REG(GPION + 24u) = BIT(9u + (on ? 16u : 0u));
#endif
}

static void cage_power(bool on)
{
#ifdef ETH_SFP1_PEER
    REG(GPIOP + 24u) = BIT(19);
#else
    REG(GPIOP + 24u) = BIT(3u + (on ? 0u : 16u));
#endif
#if !defined(ETH_RAVEN_BRIDGE) || defined(ETH_RAVEN_STAGE2)
    REG(GPION + 24u) = BIT(10u + (on ? 0u : 16u));
#endif
}

void sfp_link_shutdown(void)
{
    if (LOG[11] == 1u) {
        transmitters(false);
        cage_power(false);
    }
}

static uint32_t cage_status(unsigned lane)
{
    const uint32_t n = REG(GPION + 16u), p = REG(GPIOP + 16u);
    if (lane == 0u) {
        return ((n & 1u) << 3) | (p & 7u);
    }
    return ((p >> 12) & 1u) | ((p >> 13) & 2u) | ((n >> 9) & 4u) | ((p >> 12) & 8u);
}

#ifdef RAVEN_STANDALONE
enum cage_state { CAGE_OFF, CAGE_STARTING, CAGE_ON, CAGE_FAULT };

static void set_cage_power(unsigned lane, bool on)
{
    const uint32_t port = lane ? GPION : GPIOP;
    const unsigned pin = lane ? 10u : 3u;
    REG(port + 24u) = BIT(pin + (on ? 0u : 16u));
}

static void set_cage_tx(unsigned lane, bool on)
{
    const uint32_t port = lane ? GPION : GPIOG;
    const unsigned pin = lane ? 9u : 11u;
    REG(port + 24u) = BIT(pin + (on ? 16u : 0u));
}

bool sfp_cage_online(unsigned lane)
{
    return LOG[37u + lane] == CAGE_ON;
}

bool sfp_cage_step(unsigned lane, uint32_t now)
{
    volatile uint32_t *const state = LOG + 37u + lane;
    volatile uint32_t *const since = LOG + 39u + lane;
    const uint32_t status = cage_status(lane);

    if (status & BIT(0)) {
        if (*state != CAGE_OFF) {
            set_cage_tx(lane, false);
            set_cage_power(lane, false);
            *state = CAGE_OFF;
        }
        *since = now;
        return false;
    }

    if (*state == CAGE_OFF && now - *since >= 50u) {
        set_cage_tx(lane, false);
        set_cage_power(lane, true);
        *since = now;
        *state = CAGE_STARTING;
        return false;
    }

    if ((*state == CAGE_STARTING || *state == CAGE_ON) && !(status & BIT(3))) {
        set_cage_tx(lane, false);
        set_cage_power(lane, false);
        *state = CAGE_FAULT; /* Removal clears only this cage's fault. */
        return false;
    }

    if (*state == CAGE_STARTING && now - *since >= 350u) {
        set_cage_tx(lane, true);
        *state = CAGE_ON;
    }
    return *state == CAGE_ON;
}
#endif

#ifdef ETH_SFP_FORWARD
bool sfp_cages_healthy(void)
{
    const uint32_t first = cage_status(0);
#if defined(ETH_RAVEN_BRIDGE) && !defined(ETH_RAVEN_STAGE2)
    return (first & 0x0bu) == BIT(3);
#else
    const uint32_t second = cage_status(1);
    return (first & 0x0bu) == BIT(3) && (second & 0x0bu) == BIT(3);
#endif
}
#endif

static bool setup_lane(unsigned lane, bool ref125, read_reg read, write_reg write)
{
    const uint32_t sd = 0x30008u + 32u * lane;
    const uint32_t pll = sd + 8u;
    const uint32_t dev = DEV_BASE(lane);
    const uint32_t mode_mask = SD_RESET | (3u << 16) | BIT(15) | BIT(10) |
                               BIT(9) | (3u << 6) | BIT(3) | BIT(0);
    LOG[3] = lane;
    if (!write(sd, SD_RESET | BIT(27), SD_RESET | BIT(27))) return false;
    eth_power_wait_after_spi_config();
    if (!write(sd, mode_mask, (2u << 16) | BIT(10) | (2u << 6)) ||
        !write(pll, BIT(18) | BIT(17) | 127u, BIT(18) | (ref125 ? BIT(17) | 40u : 100u))) return false;
    eth_power_wait_after_spi_config();
    if (!write(sd, BIT(27), 0u)) return false;
    eth_power_wait_after_spi_config();
    if (!write(pll, BIT(16), BIT(16))) return false;
    eth_power_wait_after_spi_config();
    eth_power_wait_after_spi_config();
    uint32_t state = 0;
    if (!read(sd + 12u, &state) || !(state & BIT(6))) {
        LOG[4 + 3 * lane] = state;
        return false;
    }
    if (!write(sd, BIT(11), BIT(11))) return false;
    eth_power_wait_after_spi_config();
    if (!write(sd, BIT(14) | BIT(5), BIT(14) | BIT(5))) return false;
    eth_power_wait_after_spi_config();
    if (!read(sd + 12u, &state) || (state & SD_LOCKS) != SD_LOCKS) {
        LOG[4 + 3 * lane] = state;
        return false;
    }
    LOG[4 + 3 * lane] = state;
    /* Use 1000BASE-X coding and fixed gigabit MAC settings.
       Leave QSYS forwarding disabled for the crossed-fiber test. */
    return write(sd, BIT(12) | BIT(2), BIT(12) | BIT(2)) &&
           write(dev + PCS_MODE_CFG, BIT(1) | BIT(0), 0u) &&
           write(dev + PCS_SD_CFG, BIT(0), 0u) &&
           write(dev + PCS_CFG, BIT(0), BIT(0)) &&
           write(dev + PCS_ANEG_CFG, BIT(0), 0u) &&
           write(dev + 0x18u, 0x11u, 0x11u) &&
           write(dev + 0x14u, 0x11u, 0x11u) &&
           write(dev, BIT(3), 0u) &&
           write(dev, 0xffu, 1u);
}

static uint32_t loopback_status(uint32_t control, uint32_t pcs, read_reg read, write_reg write)
{
    if (!write(control, BIT(0), BIT(0))) return UINT32_MAX;
    uint32_t status = UINT32_MAX;
    for (unsigned sample = 0; sample < 20u; ++sample) {
        eth_power_wait_after_spi_config();
        if (!read(pcs, &status)) { status = UINT32_MAX; break; }
        if ((status & 0x11u) == 0x11u) break;
    }
    return write(control, BIT(0), 0u) ? status : UINT32_MAX;
}

static void capture_loopbacks(read_reg read, write_reg write)
{
    for (unsigned lane = 0; lane < 2u; ++lane) {
        const uint32_t sd = 0x30008u + 32u * lane;
        const uint32_t dev = DEV_BASE(lane);
        const unsigned slot = 13u + 4u * lane;
        uint32_t value;
        LOG[slot] = read(sd + 12u, &value) ? value : UINT32_MAX;
        LOG[slot + 1u] = read(dev, &value) ? value : UINT32_MAX;
        LOG[slot + 2u] = read(dev + PCS_CFG, &value) ? value : UINT32_MAX;
    }

    sfp_link_shutdown();
    for (unsigned lane = 0; lane < 2u; ++lane) {
        const uint32_t sd = 0x30008u + 32u * lane;
        const uint32_t pcs = DEV_BASE(lane) + PCS_LINK_STATUS;
        const unsigned slot = 16u + 4u * lane;
        LOG[slot] = loopback_status(sd, pcs, read, write);
        LOG[21u + lane] = loopback_status(DEV_BASE(lane) + PCS_LB_CFG, pcs, read, write);
    }
}

void sfp_link_test(read_reg read, write_reg write)
{
    REG(0x56028a5cu) = BIT(6) | BIT(13) | BIT(15) | BIT(18);
    (void)REG(0x5602825cu);
    transmitters(false);
    cage_power(false);
    pin_output(GPIOG, 11, true);
    pin_output(GPION, 9, true);
    pin_output(GPIOP, 3, false);
    pin_output(GPION, 10, false);
    pin_input(GPION, 0);
    pin_input(GPION, 11);
    pin_input(GPIOP, 0);
    pin_input(GPIOP, 1);
    pin_input(GPIOP, 2);
    pin_input(GPIOP, 12);
    pin_input(GPIOP, 14);
    pin_input(GPIOP, 15);

    SVMCR3 |= 3u;
    for (unsigned i = 0; (SVMCR3 & (3u << 16)) != (3u << 16); ++i) {
        if (i == 1000000u) { LOG[1] = 3; return; }
    }
    SVMCR3 |= 3u << 8;
    LOG[11] = 1u;

    uint32_t strapping;
    if (!read(0x10118u, &strapping) || !write(0x30048u, BIT(0), 0u)) {
        LOG[1] = 4;
        return;
    }
    LOG[2] = strapping;
    const bool ref125 = (strapping & 3u) == 1u || (strapping & 3u) == 2u;
#if (defined(ETH_RAVEN_BRIDGE) && !defined(ETH_RAVEN_STAGE2)) || defined(ETH_SFP1_PEER)
#ifdef ETH_SFP1_PEER
    const unsigned lane = 1u;
#else
    const unsigned lane = 0u;
#endif
    if (!setup_lane(lane, ref125, read, write)) { LOG[1] = 5u; return; }
    if (!(cage_status(lane) & BIT(3))) { LOG[1] = 6u; return; }
    cage_power(true);
    for (unsigned i = 0; i < 70u; ++i) {
        if (!(cage_status(lane) & BIT(3))) {
            sfp_link_shutdown();
            LOG[1] = 6u;
            return;
        }
        eth_power_wait_after_spi_config();
    }
    if (cage_status(lane) & BIT(0)) { sfp_link_shutdown(); LOG[1] = 7u; return; }
    transmitters(true);
    LOG[1] = 2u; /* Local setup ready. The remote peer can start later. */
    return;
#endif
    for (unsigned lane = 0; lane < 2u; ++lane) {
        if (!setup_lane(lane, ref125, read, write)) { LOG[1] = 5; return; }
    }

#ifdef ETH_SFP_LOOPBACK
    capture_loopbacks(read, write);
    const uint32_t dev5 = LOG[16], dev6 = LOG[20];
    const bool passed = dev5 != UINT32_MAX && dev6 != UINT32_MAX &&
                        (dev5 & 0x11u) == 0x11u && (dev6 & 0x11u) == 0x11u;
    __asm volatile ("dmb" ::: "memory");
    LOG[1] = passed ? 12u : 13u;
    return;
#endif

#ifdef RAVEN_STANDALONE
    for (unsigned lane = 0; lane < 2u; ++lane) {
        LOG[37u + lane] = CAGE_OFF;
        LOG[39u + lane] = 0u;
    }
    LOG[1] = 2u; /* Both PCS instances are configured independently of module presence. */
    return;
#endif
    uint32_t result = 6u;
    if ((cage_status(0) & cage_status(1) & BIT(3)) == 0u) {
        LOG[1] = result;
        return;
    }
    cage_power(true);
    for (unsigned i = 0; i < 70u; ++i) {
        if ((cage_status(0) & cage_status(1) & BIT(3)) == 0u) goto done;
        eth_power_wait_after_spi_config();
    }
    if ((cage_status(0) | cage_status(1)) & BIT(0)) { result = 7u; goto done; }

    transmitters(true);
#ifdef ETH_RAVEN_STAGE2
    LOG[1] = 2u; /* Both lanes can wait for the independently booting peer. */
    return;
#endif
    /* Recalibrate the receiver once the modules have had time to emit light. */
    for (unsigned wait = 0; wait < 20u; ++wait) {
        if ((cage_status(0) & cage_status(1) & BIT(3)) == 0u) goto done;
        eth_power_wait_after_spi_config();
    }
    result = 9u;
    for (unsigned lane = 0; lane < 2u; ++lane) {
        const uint32_t sd = 0x30008u + 32u * lane;
        if (!write(sd, BIT(8), BIT(8))) goto done;
        eth_power_wait_after_spi_config();
        if (!write(sd, BIT(8), 0u)) goto done;
        eth_power_wait_after_spi_config();
    }
    result = 8u;
    unsigned stable = 0;
    for (unsigned i = 0; i < 300u; ++i) {
        bool up = true;
        for (unsigned lane = 0; lane < 2u; ++lane) {
            const unsigned slot = 4u + 3u * lane;
            const uint32_t status = cage_status(lane);
            LOG[slot + 2u] = status | BIT(31);
            if (!(status & BIT(3))) { result = 6u; goto done; }
            if ((status & BIT(0)) || (i >= 20u && (status & BIT(1)))) { result = 7u; goto done; }
            uint32_t pcs;
            if (!read(DEV_BASE(lane) + PCS_LINK_STATUS, &pcs)) { result = 9u; goto done; }
            LOG[slot + 1u] = pcs;
            up = up && !(status & (BIT(1) | BIT(2))) && (pcs & 0x11u) == 0x11u;
        }
        stable = up ? stable + 1u : 0u;
        if (stable == 3u) { result = 2u; break; }
        eth_power_wait_after_spi_config();
    }
done:
    if (result == 8u) capture_loopbacks(read, write);
#ifdef ETH_SFP_FORWARD
    if (result != 2u) sfp_link_shutdown();
#else
    sfp_link_shutdown();
#endif
    __asm volatile ("dmb" ::: "memory");
    LOG[1] = result;
}
