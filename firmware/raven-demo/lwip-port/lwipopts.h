#ifndef RAVEN_LWIPOPTS_H
#define RAVEN_LWIPOPTS_H
#define NO_SYS 1
#define SYS_LIGHTWEIGHT_PROT 0
#define LWIP_SOCKET 0
#define LWIP_NETCONN 0
#define LWIP_IPV6 0
#define LWIP_UDP 0
#define LWIP_RAW 0
#define LWIP_DNS 0
#define LWIP_DHCP 0
#define LWIP_AUTOIP 0
#define LWIP_STATS 1
#define LWIP_NETIF_TX_SINGLE_PBUF 1
#define LWIP_NETIF_HOSTNAME 0
#define LWIP_RAND() raven_lwip_rand()
#define MEM_ALIGNMENT 4
#define MEM_SIZE (32 * 1024)
#define PBUF_POOL_SIZE 48
#define PBUF_POOL_BUFSIZE 1536
#define TCP_MSS 1460
#define TCP_WND (44 * TCP_MSS)
#define TCP_SND_BUF (8 * TCP_MSS)
#define MEMP_NUM_TCP_SEG 48
#define MEMP_NUM_TCP_PCB 4
#define MEMP_NUM_TCP_PCB_LISTEN 2
#define IP_REASSEMBLY 0
#define IP_FRAG 0
#endif
