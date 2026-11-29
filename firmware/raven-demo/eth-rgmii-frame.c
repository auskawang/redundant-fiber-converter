#include <stdbool.h>
#include <stdint.h>

#define REG32(address) (*(volatile uint32_t *)(address))
#define ETH(offset) REG32(0x58036000u + (offset))
#define LOG ((volatile uint32_t *)0x34187500u)
#define BUF_SIZE 1536u
#ifdef ETH_RGMII_IPERF
#include "lwip/pbuf.h"
#define TX_RING_COUNT 16u
#define RX_RING_COUNT 32u
bool raven_lwip_start(void);
void raven_lwip_poll(uint32_t now);
void raven_lwip_receive(const volatile uint8_t *data, uint16_t length);
#else
#define TX_RING_COUNT 2u
#if defined(RAVEN_FRER_WARNING)
#define RX_RING_COUNT 32u
#elif defined(RAVEN_OPTICAL_FAILOVER)
#define RX_RING_COUNT 8u
#else
#define RX_RING_COUNT 2u
#endif
#endif
#define OWN (1u << 31)
#ifdef ETH_RAVEN_STAGE2
#include "raven-dom.h"
#define MGMT ((volatile uint32_t *)0x34187700u)
#define OPTICAL ((volatile uint32_t *)0x34187600u)
#ifdef RAVEN_STANDALONE
#define HEARTBEAT_MS 40u
#else
#define HEARTBEAT_MS 100u
#endif
#define PEER_LOG_WORDS 9u
#endif
#define FIRST_LAST (3u << 28)

#ifdef RAVEN_TELEMETRY
enum { TELEMETRY_WORDS = 306, TELEMETRY_BYTES = 4 * TELEMETRY_WORDS };
#endif

struct bench_dma {
    volatile uint32_t tx[TX_RING_COUNT][4];
    volatile uint32_t rx[RX_RING_COUNT][4];
    volatile uint8_t tx_data[TX_RING_COUNT][BUF_SIZE];
    volatile uint8_t rx_data[RX_RING_COUNT][BUF_SIZE];
    unsigned tx_index;
    unsigned rx_index;
#ifdef ETH_RAVEN_STAGE2
    unsigned next_heartbeat_lane;
#else
    unsigned last_request_ms;
#endif
    unsigned tx_pending;
#ifdef RAVEN_TELEMETRY
    uint8_t peer_snapshot[TELEMETRY_BYTES];
    uint32_t peer_snapshot_ms;
    uint32_t last_snapshot_tx_ms;
    bool peer_snapshot_valid;
#endif
#ifdef ETH_RGMII_IPERF
    unsigned tx_reclaim;
    unsigned tx_inflight;
#endif
#ifdef ETH_RGMII_UDP
    uint8_t peer_mac[6];
    bool peer_valid;
    unsigned udp_start_ms;
#endif
};

/* Dedicated AXISRAM2 scratch. Above the SRAM app stack at 0x34188000. */
#define DMA ((struct bench_dma *)0x34189000u)
#if defined(ETH_RGMII_IPERF) || defined(RAVEN_FRER_WARNING)
_Static_assert(sizeof(struct bench_dma) <= 0x341a0000u - 0x34189000u,
               "Benchmark DMA rings overlap the firmware image");
#endif
#ifndef ETH_LOCAL_OCTET
#define ETH_LOCAL_OCTET 42u
#define ETH_MAC_SUFFIX 0x4eu
#else
#define ETH_MAC_SUFFIX (0x4eu + ETH_LOCAL_OCTET - 42u)
#endif
#ifndef ETH_RGMII_IPERF
static const uint8_t mac[] = {0x02, 0x52, 0x41, 0x56, 0x45, ETH_MAC_SUFFIX};
static const uint8_t local_ip[] = {192, 168, 50, ETH_LOCAL_OCTET};
static const uint8_t peer_ip[] = {192, 168, 50, ETH_RGMII_PEER_OCTET};

#endif

static void barrier(void)
{
    __asm volatile ("dmb" ::: "memory");
}

static void arm_receive(unsigned index)
{
    DMA->rx[index][0] = (uint32_t)(uintptr_t)DMA->rx_data[index];
    DMA->rx[index][1] = 0;
    DMA->rx[index][2] = 0;
    barrier();
    DMA->rx[index][3] = OWN | (1u << 24);
}

void eth_rgmii_frame_reset(void)
{
    LOG[0] = 0x52474d46u;
    for (unsigned i = 1; i < 30u; ++i) LOG[i] = 0;
#ifdef ETH_RAVEN_STAGE2
    for (unsigned i = 0; i < 4u + 2u * PEER_LOG_WORDS; ++i) MGMT[i] = 0u;
    MGMT[22] = 0x52415635u;
    MGMT[23] = 0u; /* SWD request: block, SFP0, or SFP1 (1, 2, 3). */
#ifdef RAVEN_STANDALONE
    MGMT[24] = 1u;
    MGMT[29] = 0u; /* Optical lane proposal or active route. */
    MGMT[30] = 0u; /* Start of the SFP0 startup preference window. */
    MGMT[31] = 0u; /* First unconfirmed sample on the active lane. */
    MGMT[32] = 0u; /* Last installed route. */
    MGMT[33] = 0u; /* First startup proposal, published after snapshot. */
    MGMT[42] = 0u; /* Qualified standby LED indicators. */
    for (unsigned i = 44u; i <= 47u; ++i) MGMT[i] = 0u;
    MGMT[48] = 0x484f4631u; /* Handoff timing layout. */
    for (unsigned i = 49u; i <= 58u; ++i) MGMT[i] = 0u;
#ifdef RAVEN_OPTICAL_FAILOVER
    MGMT[43] = 0u; /* Committed RX failover destination. */
#endif
#else
    MGMT[24] = 2u;
#endif
    MGMT[25] = 0u; /* Last request result. */
    MGMT[26] = 0u; /* Automatic failover state. */
    MGMT[27] = 0u; /* Automatic break timestamp. */
    MGMT[28] = 0u; /* Automatic make timestamp. */
    for (unsigned i = 0; i < 4u; ++i) RAVEN_DOM[i].sequence = 0u;
#ifdef RAVEN_FRER_SCRIPTED
    RAVEN_FRER_TEST = 1u;
    for (unsigned i = 0; i < 8u; ++i) RAVEN_FRER_TIMING[i] = 0u;
    RAVEN_FRER_TIMING[0] = 0x52544336u;
#endif
#ifdef RAVEN_TELEMETRY
    volatile uint32_t *const published_adc = (volatile uint32_t *)0x34187960u;
    for (unsigned word = 0; word < 18u; ++word) published_adc[word] = 0u;
#endif
    MGMT[1] = RAVEN_BOARD_ID;
    MGMT[0] = 0x52415632u;
#endif
}

bool eth_rgmii_frame_start(void)
{
    /* ETH1 RIMU 6, secure privileged CID1 for the DMA buffers. */
    const uint32_t attributes = 0x310u;
    REG32(0x54024c28u) = (REG32(0x54024c28u) & ~0x370u) | attributes;
    if ((REG32(0x54024c28u) & 0x370u) != attributes) {
        LOG[1] = 2u;
        return false;
    }
    ETH(0x1000u) = 1u;
    for (unsigned attempt = 0; ETH(0x1000u) & 1u; ++attempt) {
        if (attempt == 1000000u) {
            LOG[1] = 3u;
            return false;
        }
    }

    DMA->tx_index = 0;
    DMA->rx_index = 0;
#ifdef ETH_RAVEN_STAGE2
    DMA->next_heartbeat_lane = 0;
#else
    DMA->last_request_ms = 0;
#endif
#ifdef ETH_RGMII_UDP
    DMA->peer_valid = false;
    DMA->udp_start_ms = 0;
#endif
    DMA->tx_pending = 0;
#ifdef RAVEN_TELEMETRY
    DMA->peer_snapshot_valid = false;
    DMA->last_snapshot_tx_ms = 0;
    for (unsigned word = 0; word < 3u; ++word) REG32(0x34187954u + 4u * word) = 0u;
#endif
#ifdef ETH_RGMII_IPERF
    DMA->tx_reclaim = 0;
    DMA->tx_inflight = 0;
#endif
    for (unsigned i = 0; i < RX_RING_COUNT; ++i) {
        if (i < TX_RING_COUNT) {
            for (unsigned word = 0; word < 4u; ++word) DMA->tx[i][word] = 0;
        }
        arm_receive(i);
    }

    ETH(0x0300u) = (ETH_MAC_SUFFIX << 8) | 0x45u;
    ETH(0x0304u) = 0x56415202u;
    ETH(0x00a0u) = (ETH(0x00a0u) & ~3u) | 2u; /* RX queue 0, DCB. */
    const uint32_t tx_queue = ETH(0x0d00u);
    LOG[22] = tx_queue;
    LOG[24] = ETH(0x0120u);
    const uint32_t queue_size_mask = 0xfu << 16;
    const uint32_t queue_2k = 7u << 16; /* (TQS + 1) * 256 bytes. */
    if (((LOG[24] >> 6) & 0x1fu) < 4u) {
        LOG[1] = 7u;
        return false;
    }
    const uint32_t queue_size = (tx_queue & queue_size_mask) < queue_2k ?
                                queue_2k : tx_queue & queue_size_mask;
    ETH(0x0d00u) = (tx_queue & ~(queue_size_mask | 0x0cu)) | queue_size | 0x0au;
    LOG[23] = ETH(0x0d00u);
    if ((LOG[23] & (queue_size_mask | 0x0eu)) != (queue_size | 0x0au)) {
        LOG[1] = 7u;
        return false;
    }
    const uint32_t rx_queue = ETH(0x0d30u);
    const uint32_t rx_size_mask = 0xfu << 20;
    const uint32_t rx_queue_2k = 7u << 20; /* (RQS + 1) * 256 bytes. */
    const uint32_t rx_store_forward = 1u << 5;
    LOG[26] = rx_queue;
    if ((LOG[24] & 0x1fu) < 4u) {
        LOG[1] = 8u;
        return false;
    }
    const uint32_t rx_size = (rx_queue & rx_size_mask) < rx_queue_2k ?
                             rx_queue_2k : rx_queue & rx_size_mask;
    ETH(0x0d30u) = (rx_queue & ~rx_size_mask) | rx_size | rx_store_forward;
    LOG[27] = ETH(0x0d30u);
    if ((LOG[27] & (rx_size_mask | rx_store_forward)) != (rx_size | rx_store_forward)) {
        LOG[1] = 8u;
        return false;
    }
    ETH(0x1100u) = 0; /* Four consecutive 32-bit words per descriptor. */
    ETH(0x1104u) = 8u << 16;
    ETH(0x1108u) = (8u << 16) | (BUF_SIZE << 1);
    ETH(0x1114u) = (uint32_t)(uintptr_t)DMA->tx[0];
    ETH(0x111cu) = (uint32_t)(uintptr_t)DMA->rx[0];
    ETH(0x112cu) = TX_RING_COUNT - 1u;
    ETH(0x1130u) = RX_RING_COUNT - 1u;
    ETH(0x1160u) = 0xffffffffu;
    barrier();
    ETH(0x1120u) = (uint32_t)(uintptr_t)DMA->tx[0];
    ETH(0x1128u) = (uint32_t)(uintptr_t)DMA->rx[RX_RING_COUNT - 1u];
    ETH(0x0000u) = (1u << 13) | 3u; /* 1 Gb/s, full duplex, RX and TX. */
    ETH(0x1104u) |= 1u;
    ETH(0x1108u) |= 1u;
#ifdef ETH_RGMII_IPERF
    if (!raven_lwip_start()) {
        LOG[1] = 11u;
        return false;
    }
#endif
    LOG[1] = 1u;
    return true;
}

#ifndef ETH_RGMII_IPERF
static bool equal_bytes(const volatile uint8_t *a, const uint8_t *b, unsigned size)
{
    for (unsigned i = 0; i < size; ++i) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

static void queue_frame(unsigned length, unsigned kind)
{
    const unsigned index = DMA->tx_index;
    DMA->tx[index][0] = (uint32_t)(uintptr_t)DMA->tx_data[index];
    DMA->tx[index][1] = 0;
    DMA->tx[index][2] = length;
    barrier();
    DMA->tx[index][3] = OWN | FIRST_LAST | length;
    barrier();
    DMA->tx_pending = kind;
    ++LOG[2];
    ETH(0x1120u) = (uint32_t)(uintptr_t)DMA->tx[index ^ 1u];
}

#ifndef ETH_RAVEN_STAGE2
static void send_arp(unsigned now)
{
    static const uint8_t arp_header[] = {0, 1, 8, 0, 6, 4, 0, 1};
    const unsigned index = DMA->tx_index;
    volatile uint8_t *const data = DMA->tx_data[index];
    for (unsigned i = 0; i < 60u; ++i) data[i] = 0;
    for (unsigned i = 0; i < 6u; ++i) {
        data[i] = 0xffu;
        data[6u + i] = mac[i];
        data[22u + i] = mac[i];
    }
    data[12] = 8u;
    data[13] = 6u;
    for (unsigned i = 0; i < sizeof(arp_header); ++i) data[14u + i] = arp_header[i];
    for (unsigned i = 0; i < 4u; ++i) {
        data[28u + i] = local_ip[i];
        data[38u + i] = peer_ip[i];
    }

    queue_frame(60u, 1u);
    DMA->last_request_ms = now;
}

#endif

static uint16_t be16(const volatile uint8_t *data)
{
    return (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
}

static uint16_t checksum(const volatile uint8_t *data, unsigned length)
{
    uint32_t sum = 0;
    for (; length >= 2u; length -= 2u, data += 2) sum += be16(data);
    if (length) sum += (uint32_t)data[0] << 8;
    while (sum >> 16) sum = (sum & 0xffffu) + (sum >> 16);
    return (uint16_t)~sum;
}

static void set_checksum(volatile uint8_t *data, unsigned length, unsigned field)
{
    data[field] = 0;
    data[field + 1u] = 0;
    const uint16_t sum = checksum(data, length);
    data[field] = (uint8_t)(sum >> 8);
    data[field + 1u] = (uint8_t)sum;
}

static void reply_arp(const volatile uint8_t *request, unsigned l2)
{
    const unsigned body = l2 - 14u;
    const unsigned out_l2 = l2 > 14u ? 18u : 14u;
    volatile uint8_t *const reply = DMA->tx_data[DMA->tx_index];
    for (unsigned i = 0; i < 60u; ++i) reply[i] = 0;
    for (unsigned i = 12u; i < out_l2; ++i) reply[i] = request[i];
    if (out_l2 == 18u) {
        reply[16] = 0x08u;
        reply[17] = 0x06u;
#ifdef RAVEN_TELEMETRY
        if (request[body + 28u] == 192u && request[body + 29u] == 168u &&
            request[body + 30u] == 50u && request[body + 31u] == 9u + RAVEN_BOARD_ID)
            reply[15] = 100u;
#endif
    }
    for (unsigned i = 0; i < 28u; ++i) reply[out_l2 + i] = request[l2 + i];
    const unsigned out_body = out_l2 - 14u;
    for (unsigned i = 0; i < 6u; ++i) {
        reply[i] = request[6u + i];
        reply[6u + i] = mac[i];
        reply[out_body + 22u + i] = mac[i];
        reply[out_body + 32u + i] = request[body + 22u + i];
    }
    reply[out_body + 21u] = 2;
    for (unsigned i = 0; i < 4u; ++i) {
        reply[out_body + 28u + i] = local_ip[i];
        reply[out_body + 38u + i] = request[body + 28u + i];
    }
    queue_frame(60u, 1u);
    ++LOG[15];
}

static void handle_ipv4(const volatile uint8_t *request, unsigned size, unsigned l2)
{
    if (size < l2 + 28u || !equal_bytes(request, mac, 6u)) return;
    const volatile uint8_t *ip = request + l2;
    if (ip[0] != 0x45u || ip[9] != 1u ||
#ifndef ETH_RAVEN_BRIDGE
        !equal_bytes(ip + 12u, peer_ip, 4u) ||
#endif
        !equal_bytes(ip + 16u, local_ip, 4u)) return;
    const unsigned ip_length = be16(ip + 2u);
    if (ip_length < 28u || ip_length > size - l2 || ip_length > 1500u ||
        (be16(ip + 6u) & 0xbfffu) || ip[20] != 8u || ip[21] != 0u ||
        checksum(ip, 20u) || checksum(ip + 20u, ip_length - 20u)) return;

    ++LOG[16];
    if (DMA->tx_pending) return;
    volatile uint8_t *const reply = DMA->tx_data[DMA->tx_index];
    volatile uint8_t *out = reply + l2;
    const unsigned length = ip_length + l2;
    for (unsigned i = 0; i < length; ++i) reply[i] = request[i];
    for (unsigned i = length; i < 60u; ++i) reply[i] = 0;
    for (unsigned i = 0; i < 6u; ++i) {
        reply[i] = request[6u + i];
        reply[6u + i] = mac[i];
    }
    for (unsigned i = 0; i < 4u; ++i) {
        out[12u + i] = local_ip[i];
        out[16u + i] = ip[12u + i];
    }
    out[8] = 64u;
    out[20] = 0u;
    set_checksum(out, 20u, 10u);
    set_checksum(out + 20u, ip_length - 20u, 2u);
    queue_frame(length < 60u ? 60u : length, 2u);
}

#ifdef ETH_RGMII_UDP
#define UDP_PAYLOAD 1472u
#define UDP_FRAME 1514u
#define UDP_DURATION_MS 10000u

static void put_be16(volatile uint8_t *data, unsigned value)
{
    data[0] = (uint8_t)(value >> 8);
    data[1] = (uint8_t)value;
}

static void queue_udp(void)
{
    volatile uint8_t *const data = DMA->tx_data[DMA->tx_index];
    for (unsigned i = 0; i < UDP_FRAME; ++i) data[i] = 0;
    for (unsigned i = 0; i < 6u; ++i) {
        data[i] = DMA->peer_mac[i];
        data[6u + i] = mac[i];
    }
    put_be16(data + 12u, 0x0800u);
    data[14] = 0x45u;
    put_be16(data + 16u, UDP_FRAME - 14u);
    put_be16(data + 18u, LOG[19]);
    put_be16(data + 20u, 0x4000u);
    data[22] = 64u;
    data[23] = 17u;
    for (unsigned i = 0; i < 4u; ++i) {
        data[26u + i] = local_ip[i];
        data[30u + i] = peer_ip[i];
    }
    set_checksum(data + 14u, 20u, 10u);
    put_be16(data + 34u, 5001u);
    put_be16(data + 36u, 5001u);
    put_be16(data + 38u, UDP_PAYLOAD + 8u);
    /* IPv4 permits an omitted UDP checksum. The receiver checks the test signature. */
    data[42] = 'R'; data[43] = 'V'; data[44] = 'U'; data[45] = '1';
    const unsigned sequence = LOG[19];
    for (unsigned i = 0; i < 4u; ++i) data[46u + i] = (uint8_t)(sequence >> (24u - 8u * i));
    ++LOG[19];
    queue_frame(UDP_FRAME, 3u);
}

static void udp_step(unsigned now)
{
    if (!DMA->peer_valid || LOG[20] == 2u) return;
    if (!LOG[20]) {
        DMA->udp_start_ms = now;
        LOG[20] = 1u;
    }
    const unsigned elapsed = now - DMA->udp_start_ms;
    if (elapsed >= UDP_DURATION_MS) {
        if (!DMA->tx_pending) {
            LOG[21] = elapsed;
            LOG[20] = 2u;
        }
    } else if (!DMA->tx_pending && LOG[19] < (elapsed * 10000u) / (UDP_PAYLOAD * 8u)) {
        queue_udp();
    }
}
#endif

#ifdef ETH_RAVEN_STAGE2
static uint32_t management_word(const volatile uint8_t *data)
{
    return ((uint32_t)be16(data) << 16) | be16(data + 2u);
}

static void store_management_word(volatile uint8_t *data, uint32_t value)
{
    for (unsigned i = 0; i < 4u; ++i) data[i] = (uint8_t)(value >> (24u - 8u * i));
}

#ifdef RAVEN_TELEMETRY
#define PEER_TELEMETRY_MAGIC 0x52545331u
#define PEER_TELEMETRY_SIZE (64u + TELEMETRY_BYTES)
#define PEER_DIAG ((volatile uint32_t *)0x34187954u)
_Static_assert(PEER_TELEMETRY_SIZE <= BUF_SIZE, "Peer heartbeat must fit in the DMA buffer");
static void encode_telemetry(volatile uint8_t *dst);
#endif

static void receive_heartbeat(const volatile uint8_t *data, unsigned size)
{
    const unsigned vlan = be16(data + 14u) & 0xfffu;
    if (vlan < 101u || vlan > 102u || be16(data + 16u) != 0x88b5u) return;
    const unsigned lane = vlan - 101u;
    const unsigned peer_board = 3u - RAVEN_BOARD_ID;
    if (size < 34u || management_word(data + 18u) != 0x52415632u ||
        data[22] != peer_board ||
#ifdef RAVEN_FRER_WARNING
        (data[25] >= 6u ? (data[23] & 0xf9u) : data[23]) != lane ||
#else
        data[23] != lane ||
#endif
        (data[25] < 1u || data[25] > 8u) ||
        !equal_bytes(data + 6u, mac, 5u) || data[11] != 0x4du + peer_board) {
        ++MGMT[3];
        return;
    }

    volatile uint32_t *const link = MGMT + 4u + lane * PEER_LOG_WORDS;
    link[2] = management_word(data + 26u);
    const uint32_t echo = management_word(data + 30u);
    if (echo != 0u && echo <= link[0] && echo != link[3]) {
        link[3] = echo;
        link[8] = MGMT[2];
    }
#ifdef RAVEN_OPTICAL_FAILOVER
    if (RAVEN_BOARD_ID == 2u && data[25] >= 4u && (data[24] & 0xc0u) == 0x40u) {
        if ((link[5] & 0xc0u) != 0x40u || MGMT[49] != lane + 2u) {
            MGMT[49] = lane + 2u;
            MGMT[51] = 0u;
            MGMT[52] = 0u;
            MGMT[53] = MGMT[2];
        }
        MGMT[50] = MGMT[2];
    }
#endif
    link[4] = MGMT[2];
#ifdef RAVEN_STANDALONE
    link[5] = data[25] >= 3u ? data[24] : data[24] & 0x3fu;
    if (data[25] >= 4u) link[5] |= RAVEN_PEER_POWER_ENABLED;
    if (data[25] == 5u || data[25] == 8u) link[5] |= RAVEN_PEER_RX_TRIP;
    if (data[25] >= 6u) link[5] |= RAVEN_PEER_FRER_READY;
    if (data[25] == 7u) link[5] |= RAVEN_PEER_RX_WARNING;
#ifdef RAVEN_FRER_WARNING
    if (data[25] >= 6u) {
        if (data[23] & 2u) link[5] |= RAVEN_PEER_OTHER_WARNING;
        if (data[23] & 4u) link[5] |= RAVEN_PEER_OTHER_TRIP;
    }
#endif
#else
    link[5] = data[25] >= 3u ? data[24] & 0x3fu : data[24];
#endif
    ++link[1];
    if (data[25] < 2u || size < 60u) return;
#ifdef RAVEN_TELEMETRY
    if (size >= PEER_TELEMETRY_SIZE && size <= PEER_TELEMETRY_SIZE + 4u &&
        management_word(data + 60u) == PEER_TELEMETRY_MAGIC &&
        management_word(data + 64u + 51u * 4u) == peer_board) {
        for (unsigned i = 0; i < TELEMETRY_BYTES; ++i) DMA->peer_snapshot[i] = data[64u + i];
        DMA->peer_snapshot_ms = MGMT[2];
        DMA->peer_snapshot_valid = true;
        ++PEER_DIAG[1];
    }
#endif
    for (unsigned cage = 0; cage < 2u; ++cage) {
        const volatile uint8_t *const record = data + 34u + cage * RAVEN_DOM_RECORD_BYTES;
        volatile struct raven_dom_sample *const sample = RAVEN_DOM + 2u + cage;
        const uint16_t sequence = be16(record);
        const uint32_t previous = sample->sequence;
        const uint16_t advance = (uint16_t)(sequence - previous);
        if (!sequence || record[2] < 1u || record[2] > 5u ||
            (previous && advance == 0u) ||
            (previous && advance > 0x7fffu && MGMT[2] - sample->time_ms < 5000u)) continue;
        sample->sequence = 0u;
        sample->time_ms = MGMT[2];
        sample->status = record[2];
        for (unsigned i = 0; i < 10u; ++i) sample->raw[i] = record[3u + i];
        sample->sequence = sequence;
    }
}

static void send_heartbeat(unsigned now)
{
    unsigned first = DMA->next_heartbeat_lane;
#ifdef RAVEN_OPTICAL_FAILOVER
    const unsigned priority = raven_priority_route(now);
    if (priority) {
        const unsigned preferred = priority - 2u;
        const unsigned other = preferred ^ 1u;
        const volatile uint32_t *const other_link = MGMT + 4u + other * PEER_LOG_WORDS;
        /* Give an overdue lane a send opportunity even during fast handoff. */
        first = now - other_link[6] >= 2u * HEARTBEAT_MS ? other : preferred;
    }
#endif
    for (unsigned offset = 0; offset < 2u; ++offset) {
        const unsigned lane = (first + offset) & 1u;
        volatile uint32_t *const link = MGMT + 4u + lane * PEER_LOG_WORDS;
        const uint32_t pcs = OPTICAL[33u + lane];
#ifdef RAVEN_STANDALONE
        const uint32_t coordination = MGMT[29] != lane + 2u ? 0u :
                                      (MGMT[24] == lane + 2u ? 0x80u : 0x40u);
#else
        const uint32_t failover = MGMT[26];
        const uint32_t coordination = lane && failover >= 1u && failover <= 3u
                                      ? (failover == 1u ? 0x40u : 0xc0u) : 0u;
#endif
        const uint32_t status = coordination | OPTICAL[31u + lane] |
            (pcs == UINT32_MAX ? 0u : ((pcs & 1u) << 4) | ((pcs & 16u) << 1));
#if defined(RAVEN_FRER_WARNING)
        const bool trip = raven_local_rx_trip(lane, now);
        const uint8_t protocol = RAVEN_FRER_SETUP != 3u ? (trip ? 5u : 4u) :
            (trip ? 8u : (raven_local_rx_warning(lane, now) ? 7u : 6u));
#elif defined(RAVEN_OPTICAL_FAILOVER)
        const uint8_t protocol = raven_local_rx_trip(lane, now) ? 5u : 4u;
#elif defined(RAVEN_STANDALONE)
        const uint8_t protocol = 3u;
#else
        const uint8_t protocol = 2u;
#endif
        uint8_t lane_flags = (uint8_t)lane;
#ifdef RAVEN_FRER_WARNING
        if (protocol >= 6u) {
            if (raven_local_rx_warning(lane ^ 1u, now)) lane_flags |= 2u;
            if (raven_local_rx_trip(lane ^ 1u, now)) lane_flags |= 4u;
        }
#endif
        const uint32_t advertised = status | ((uint32_t)protocol << 8) | ((uint32_t)lane_flags << 16);
#ifdef RAVEN_OPTICAL_FAILOVER
        const unsigned interval = priority == lane + 2u ? 20u : HEARTBEAT_MS;
#else
        const unsigned interval = HEARTBEAT_MS;
#endif
        if (now - link[6] < interval && advertised == link[7]) continue;

        volatile uint8_t *const frame = DMA->tx_data[DMA->tx_index];
        for (unsigned i = 0; i < 60u; ++i) frame[i] = 0u;
        for (unsigned i = 0; i < 6u; ++i) {
            frame[i] = 0xffu;
            frame[6u + i] = mac[i];
        }
        frame[12] = 0x81u;
        frame[15] = (uint8_t)(101u + lane);
        frame[16] = 0x88u;
        frame[17] = 0xb5u;
        store_management_word(frame + 18u, 0x52415632u);
        frame[22] = RAVEN_BOARD_ID;
        frame[23] = lane_flags;
        frame[24] = (uint8_t)status;
        frame[25] = protocol;
        for (unsigned cage = 0; cage < 2u; ++cage) {
            const volatile struct raven_dom_sample *const sample = RAVEN_DOM + cage;
            volatile uint8_t *const record = frame + 34u + cage * RAVEN_DOM_RECORD_BYTES;
            record[0] = (uint8_t)(sample->sequence >> 8);
            record[1] = (uint8_t)sample->sequence;
            if (!sample->sequence) continue;
            record[2] = (uint8_t)sample->status;
            if (sample->status == 5u) {
                for (unsigned i = 0; i < 10u; ++i) record[3u + i] = sample->raw[i];
            }
        }
        store_management_word(frame + 26u, ++link[0]);
        store_management_word(frame + 30u, link[2]);
        link[6] = now;
        link[7] = advertised;
        DMA->next_heartbeat_lane = lane ^ 1u;
#ifdef RAVEN_OPTICAL_FAILOVER
        if (RAVEN_BOARD_ID == 2u && MGMT[49] == lane + 2u &&
            (coordination & 0x80u) && MGMT[51] && !MGMT[52]) MGMT[52] = now;
#endif
#ifdef RAVEN_TELEMETRY
        if (!priority && now - DMA->last_snapshot_tx_ms >= 1000u &&
            link[1] && now - link[4] <= 1000u && (OPTICAL[31u + lane] & 15u) == 8u) {
            store_management_word(frame + 60u, PEER_TELEMETRY_MAGIC);
            encode_telemetry(frame + 64u);
            queue_frame(PEER_TELEMETRY_SIZE, 1u);
            DMA->last_snapshot_tx_ms = now;
            ++PEER_DIAG[0];
            return;
        }
#endif
        queue_frame(60u, 1u);
        return;
    }
}
#endif

#ifdef RAVEN_TELEMETRY
#define TEL_DIAG ((volatile uint32_t *)0x34187930u)
static void telemetry_be16(volatile uint8_t *dst, unsigned value)
{
    dst[0] = (uint8_t)(value >> 8);
    dst[1] = (uint8_t)value;
}

static void encode_telemetry(volatile uint8_t *dst)
{
    static const uint32_t blocks[][2] = {
        {0x34187500u, 15}, {0x34187600u, 35}, {0x34187700u, 59},
        {0x34187800u, 64}, {0x34187900u, 12},
        {0x34187100u, 85}, {0x34187300u, 18}, {0x34187960u, 18}
    };
    for (unsigned i = 0; i < sizeof(blocks) / sizeof(blocks[0]); ++i) {
        const volatile uint32_t *words = (const volatile uint32_t *)(uintptr_t)blocks[i][0];
        for (unsigned j = 0; j < blocks[i][1]; ++j, dst += 4u)
            store_management_word(dst, words[j]);
    }
}

static void reply_telemetry(const volatile uint8_t *request, unsigned size, unsigned l2)
{
    enum { PAYLOAD = 8 + TELEMETRY_BYTES, UDP_LEN = 8 + PAYLOAD };
    const volatile uint8_t *ip = request + l2;
    ++TEL_DIAG[3];
    TEL_DIAG[6] = size;
    TEL_DIAG[7] = l2;
    if (size < l2 + 36u || !equal_bytes(request, mac, 6u) ||
        be16(request + l2 - 2u) != 0x0800u || ip[0] != 0x45u || ip[9] != 17u ||
        be16(ip + 2u) != 36u || (be16(ip + 6u) & 0xbfffu) || checksum(ip, 20u) ||
        !equal_bytes(ip + 16u, local_ip, 4u) ||
        be16(ip + 22u) != 5004u || be16(ip + 24u) != 16u ||
        ip[12] != 192u || ip[13] != 168u || ip[14] != 50u ||
        ip[15] != 9u + RAVEN_BOARD_ID) {
        ++TEL_DIAG[4];
        return;
    }
    const uint32_t request_magic = management_word(ip + 28u);
    if (request_magic != 0x52544c31u && request_magic != 0x52545031u) return;
    if (request_magic == 0x52545031u &&
        (!DMA->peer_snapshot_valid || MGMT[2] - DMA->peer_snapshot_ms > 5000u)) {
        ++PEER_DIAG[2];
        return;
    }
    if (DMA->tx_pending) {
        ++TEL_DIAG[8];
        return;
    }

    volatile uint8_t *frame = DMA->tx_data[DMA->tx_index];
    for (unsigned i = 0; i < 46u; ++i) frame[i] = 0u;
    for (unsigned i = 0; i < 6u; ++i) {
        frame[i] = request[6u + i];
        frame[6u + i] = mac[i];
    }
    telemetry_be16(frame + 12u, 0x8100u);
    telemetry_be16(frame + 14u, 100u);
    telemetry_be16(frame + 16u, 0x0800u);
    volatile uint8_t *out = frame + 18u;
    out[0] = 0x45u;
    out[8] = 64u;
    out[9] = 17u;
    telemetry_be16(out + 2u, 20u + UDP_LEN);
    for (unsigned i = 0; i < 4u; ++i) {
        out[12u + i] = local_ip[i];
        out[16u + i] = ip[12u + i];
    }
    set_checksum(out, 20u, 10u);
    telemetry_be16(out + 20u, 5004u);
    telemetry_be16(out + 22u, be16(ip + 20u));
    telemetry_be16(out + 24u, UDP_LEN);
    store_management_word(out + 28u, request_magic);
    store_management_word(out + 32u, management_word(ip + 32u));
    volatile uint8_t *dst = out + 36u;
    if (request_magic == 0x52545031u) {
        for (unsigned i = 0; i < TELEMETRY_BYTES; ++i) dst[i] = DMA->peer_snapshot[i];
    } else {
        encode_telemetry(dst);
    }
    queue_frame(46u + PAYLOAD, 1u);
    ++TEL_DIAG[5];
}
#endif

static void handle_receive(const volatile uint8_t *data, unsigned size)
{
    static const uint8_t arp_format[] = {0, 1, 8, 0, 6, 4};
    if (size < 14u || size > BUF_SIZE) return;
    const uint16_t type = be16(data + 12);
#ifdef ETH_RAVEN_STAGE2
    if (type == 0x8100u && size >= 18u) {
#ifdef RAVEN_TELEMETRY
        const unsigned vlan = be16(data + 14u) & 0xfffu;
        if (vlan == 10u) {
            const unsigned l2 = be16(data + 16u) == 0xf1c1u ? 24u : 18u;
            if (size < l2) return;
            const uint16_t inner_type = be16(data + l2 - 2u);
            if (inner_type == 0x0800u && l2 == 18u) handle_ipv4(data, size, l2);
            else if (inner_type == 0x0806u && size >= l2 + 28u &&
                     equal_bytes(data + l2, arp_format, sizeof(arp_format)) &&
                     be16(data + l2 + 6u) == 1u && equal_bytes(data + l2 + 24u, local_ip, 4u) &&
                     !DMA->tx_pending) reply_arp(data, l2);
            return;
        }
        if (vlan == 100u) {
            if (be16(data + 16u) != 0x0800u || size < 38u) return;
            if (data[27] == 1u) handle_ipv4(data, size, 18u);
            else if (data[27] == 17u) reply_telemetry(data, size, 18u);
            return;
        }
#endif
        receive_heartbeat(data, size);
        return;
    }
#endif
    if (type == 0x0800u) {
#ifdef RAVEN_TELEMETRY
        if (size >= 42u && data[14] == 0x45u && data[23] == 17u &&
            be16(data + 36u) == 5004u && equal_bytes(data, mac, 6u)) {
            reply_telemetry(data, size, 14u);
            return;
        }
#endif
        handle_ipv4(data, size, 14u);
    } else if (type == 0x0806u && size >= 42u &&
               equal_bytes(data + 14, arp_format, sizeof(arp_format)) &&
#ifndef ETH_RAVEN_BRIDGE
               equal_bytes(data + 28, peer_ip, 4u) &&
#endif
               equal_bytes(data + 38, local_ip, 4u)) {
        const uint16_t operation = be16(data + 20);
        if (operation == 2u && equal_bytes(data, mac, 6u) && equal_bytes(data + 28, peer_ip, 4u)) {
            ++LOG[5];
#ifdef ETH_RGMII_UDP
            if (!DMA->peer_valid) {
                for (unsigned i = 0; i < 6u; ++i) DMA->peer_mac[i] = data[6u + i];
                DMA->peer_valid = true;
            }
#endif
        }
        if (operation == 1u && !DMA->tx_pending) reply_arp(data, 14u);
    }
}

#else
bool eth_rgmii_perf_transmit(struct pbuf *packet)
{
    const unsigned index = DMA->tx_index;
    if (DMA->tx_inflight == TX_RING_COUNT - 1u || packet->tot_len > BUF_SIZE) return false;
    const unsigned length = pbuf_copy_partial(packet, (void *)DMA->tx_data[index],
                                              packet->tot_len, 0u);
    if (length != packet->tot_len) return false;

    DMA->tx[index][0] = (uint32_t)(uintptr_t)DMA->tx_data[index];
    DMA->tx[index][1] = 0u;
    DMA->tx[index][2] = length;
    barrier();
    DMA->tx[index][3] = OWN | FIRST_LAST | length;
    barrier();
    DMA->tx_index = (index + 1u) % TX_RING_COUNT;
    ++DMA->tx_inflight;
    ++LOG[2];
    ETH(0x1120u) = (uint32_t)(uintptr_t)DMA->tx[DMA->tx_index];
    return true;
}

static void poll_iperf(unsigned now)
{
    raven_lwip_poll(now);
    while (DMA->tx_inflight) {
        const unsigned index = DMA->tx_reclaim;
        const uint32_t status = DMA->tx[index][3];
        if (status & OWN) break;
        if (status & (1u << 15)) {
            ++LOG[8];
            LOG[25] = status;
        } else {
            ++LOG[3];
        }
        DMA->tx_reclaim = (index + 1u) % TX_RING_COUNT;
        --DMA->tx_inflight;
    }
    /* Bound the batch so the voltage protection loop gets CPU time. */
    for (unsigned count = 0; count < 4u; ++count) {
        const unsigned index = DMA->rx_index;
        const uint32_t status = DMA->rx[index][3];
        if (status & OWN) break;
        barrier();
        const unsigned length = status & 0x7fffu;
        if ((status & FIRST_LAST) != FIRST_LAST || (status & (1u << 15)) ||
            length < 18u || length > BUF_SIZE) {
            ++LOG[6];
            LOG[28] = status;
        } else {
            ++LOG[4];
            if (length >= 1514u) ++LOG[29];
            raven_lwip_receive(DMA->rx_data[index], length);
        }
        arm_receive(index);
        barrier();
        ETH(0x1128u) = (uint32_t)(uintptr_t)DMA->rx[index];
        DMA->rx_index = (index + 1u) % RX_RING_COUNT;
    }
}
#endif

#if defined(RAVEN_FRER_SCRIPTED) && RAVEN_BOARD_ID == 2
/* Mailbox: magic, command, state, source route, arm, warning, trip, warning dwell. */
static void schedule_frer_trial(uint32_t now)
{
    volatile uint32_t *const test = RAVEN_FRER_TIMING;
    const uint32_t command = test[1];
    if (command) {
        test[1] = 0u;
        if (command == 1u) {
            RAVEN_FRER_TEST = 1u;
            test[2] = 0u;
            return;
        }
        if (test[2] || MGMT[26] != 3u || MGMT[24] < 2u || MGMT[24] > 3u ||
            (command != 62000u && command != 63000u && command != 64000u && (command < 1001u || command > 61000u))) {
            test[2] = 4u;
            RAVEN_FRER_TEST = 1u;
            return;
        }
        test[3] = MGMT[24];
        test[4] = now;
        test[5] = test[6] = 0u;
        if (command == 63000u) test[7] = 0xFFFFFFFFu;
        else if (command == 64000u) test[7] = 0xFFFFFFFEu;
        else test[7] = command == 62000u ? 0u : command - 1000u;
        test[2] = 1u;
    }
    const uint32_t lane_offset = 2u * (test[3] - 2u);
    if (test[2] == 1u && now - test[4] >= (test[7] == 0xFFFFFFFEu ? 20000u : 1000u)) {
        if (test[7] == 0xFFFFFFFFu) {
            RAVEN_FRER_TEST = 8u + lane_offset / 2u;
            test[2] = 2u;
        } else if (!test[7] || test[7] == 0xFFFFFFFEu) {
            RAVEN_FRER_TEST = 6u + lane_offset / 2u;
            test[6] = now;
            test[2] = 3u;
        } else {
            RAVEN_FRER_TEST = 2u + lane_offset;
            test[5] = now;
            test[2] = 2u;
        }
    }
    if (test[2] == 2u && test[7] == 0xFFFFFFFFu && now - test[4] >= 32000u) {
        RAVEN_FRER_TEST = 1u;
        test[2] = 4u;
    }
    if (test[2] == 2u && test[7] != 0xFFFFFFFFu && now - test[5] >= test[7]) {
        RAVEN_FRER_TEST = 3u + lane_offset;
        test[6] = now;
        test[2] = 3u;
    }
    if (test[2] == 3u && now - test[6] >= 30000u) {
        RAVEN_FRER_TEST = 1u;
        test[2] = 4u;
    }
}
#endif

void eth_rgmii_frame_step(unsigned now)
{
    if (LOG[1] != 1u) return;
#ifdef ETH_RAVEN_STAGE2
    MGMT[2] = now;
#if defined(RAVEN_FRER_SCRIPTED) && RAVEN_BOARD_ID == 2
    schedule_frer_trial(now);
#endif
#endif
    LOG[7] = ETH(0x1160u);
    if (LOG[7] & (1u << 12)) {
        LOG[1] = 4u;
        return;
    }

#ifdef ETH_RGMII_IPERF
    const uint32_t starvation = LOG[7] & (1u << 7);
    if (starvation) {
        ++((volatile uint32_t *)0x34187a40u)[8];
        ETH(0x1160u) = starvation; /* RBU is write-one-to-clear. */
    }
    poll_iperf(now);
#else
#ifdef RAVEN_OPTICAL_FAILOVER
    if (LOG[7] & (1u << 7)) {
        ++MGMT[54];
        ETH(0x1160u) = 1u << 7;
    }
#endif
    if (DMA->tx_pending && !(DMA->tx[DMA->tx_index][3] & OWN)) {
        const uint32_t completion = DMA->tx[DMA->tx_index][3];
        if (completion & (1u << 15)) {
            ++LOG[8];
            LOG[25] = completion;
        }
        else {
            ++LOG[3];
            if (DMA->tx_pending == 2u) ++LOG[17];
#ifdef ETH_RGMII_UDP
            if (DMA->tx_pending == 3u) ++LOG[18];
#endif
        }
        DMA->tx_index ^= 1u;
        DMA->tx_pending = 0;
    }

#ifdef RAVEN_OPTICAL_FAILOVER
    const unsigned rx_budget = RX_RING_COUNT;
#else
    const unsigned rx_budget = 1u;
#endif
    for (unsigned drained = 0; drained < rx_budget; ++drained) {
        const unsigned rx = DMA->rx_index;
        const uint32_t status = DMA->rx[rx][3];
        if (status & OWN) break;
        barrier();
        const volatile uint8_t *const data = DMA->rx_data[rx];
        if ((status & FIRST_LAST) != FIRST_LAST || (status & (1u << 15))) {
            ++LOG[6];
            LOG[28] = status;
        } else {
            ++LOG[4];
            if ((status & 0x7fffu) >= 1514u) ++LOG[29];
            handle_receive(data, status & 0x7fffu);
        }
        arm_receive(rx);
        barrier();
        ETH(0x1128u) = (uint32_t)(uintptr_t)DMA->rx[rx];
        DMA->rx_index = (rx + 1u) % RX_RING_COUNT;
    }

#ifdef ETH_RGMII_UDP
    udp_step(now);
    if (DMA->peer_valid) return;
#endif
#ifdef ETH_RAVEN_STAGE2
    if (!DMA->tx_pending) send_heartbeat(now);
#else
    if (!DMA->tx_pending && now - DMA->last_request_ms >= 1000u) send_arp(now);
#endif
#endif
}
