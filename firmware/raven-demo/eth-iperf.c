#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/timeouts.h"
#include "lwip/stats.h"
#include "lwip/apps/lwiperf.h"
#include "netif/ethernet.h"
#include <stdbool.h>

#define PERF_LOG ((volatile uint32_t *)0x34187a40u)

static struct netif interface;
static uint32_t network_time_ms;
static uint32_t random_state = 0x8d694c37u;

bool eth_rgmii_perf_transmit(struct pbuf *packet);
void eth_power_check_during_spi(void);

u32_t sys_now(void)
{
    return network_time_ms;
}

uint32_t raven_lwip_rand(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

void raven_lwip_assert(void)
{
    PERF_LOG[1] = 3u;
    for (;;) eth_power_check_during_spi();
}

static err_t link_output(struct netif *netif, struct pbuf *packet)
{
    (void)netif;
    return eth_rgmii_perf_transmit(packet) ? ERR_OK : ERR_MEM;
}

static err_t interface_init(struct netif *netif)
{
    static const uint8_t address[6] = {0x02, 0x52, 0x41, 0x56, 0x45, 0x4e};
    netif->name[0] = 'e';
    netif->name[1] = '1';
    netif->hwaddr_len = sizeof(address);
    for (unsigned i = 0; i < sizeof(address); ++i) netif->hwaddr[i] = address[i];
    netif->mtu = 1500u;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;
    netif->output = etharp_output;
    netif->linkoutput = link_output;
    return ERR_OK;
}

static void report(void *arg, enum lwiperf_report_type type,
                   const ip_addr_t *local, u16_t local_port,
                   const ip_addr_t *remote, u16_t remote_port,
                   u32_t bytes, u32_t duration_ms, u32_t bandwidth_kbitpsec)
{
    (void)arg;
    (void)local;
    (void)local_port;
    (void)remote;
    (void)remote_port;
    ++PERF_LOG[2];
    PERF_LOG[3] = (uint32_t)type;
    PERF_LOG[4] = bytes;
    PERF_LOG[5] = duration_ms;
    PERF_LOG[6] = bandwidth_kbitpsec;
    PERF_LOG[9] = lwip_stats.tcp.chkerr;
    PERF_LOG[10] = lwip_stats.tcp.drop;
    PERF_LOG[11] = lwip_stats.ip.chkerr;
    PERF_LOG[12] = *(volatile uint32_t *)0x58036794u; /* MAC MMC RX CRC errors. */
    __asm volatile ("dmb" ::: "memory");
    ++PERF_LOG[2];
}

bool raven_lwip_start(void)
{
    for (unsigned i = 1u; i < 13u; ++i) PERF_LOG[i] = 0u;
    PERF_LOG[0] = 0x49504552u;
    ip4_addr_t address, mask, gateway;
    IP4_ADDR(&address, 192, 168, 50, 42);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    ip4_addr_set_zero(&gateway);
    lwip_init();
    if (netif_add(&interface, &address, &mask, &gateway, NULL,
                  interface_init, ethernet_input) == NULL) return false;
    netif_set_default(&interface);
    netif_set_up(&interface);
    netif_set_link_up(&interface);
    if (lwiperf_start_tcp_server_default(report, NULL) == NULL) return false;
    PERF_LOG[1] = 1u;
    return true;
}

void raven_lwip_poll(uint32_t now)
{
    if (now != network_time_ms) {
        network_time_ms = now;
        sys_check_timeouts();
    }
}

void raven_lwip_receive(const volatile uint8_t *data, uint16_t length)
{
    struct pbuf *packet = pbuf_alloc(PBUF_RAW, length, PBUF_POOL);
    if (!packet) {
        ++PERF_LOG[7];
        return;
    }
    pbuf_take(packet, (const void *)data, length);
    if (interface.input(packet, &interface) != ERR_OK) pbuf_free(packet);
}
