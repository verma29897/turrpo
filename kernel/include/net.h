/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#ifndef TURRPO_NET_H
#define TURRPO_NET_H

#include <stdint.h>

#define ETH_ALEN         6
#define NET_MTU          1518    /* max Ethernet frame we handle (no FCS) */
#define NET_RING         8       /* receive-ring depth */
#define NET_ARP_CACHE    8

#define ETHERTYPE_ARP    0x0806u
#define ETHERTYPE_IPV4   0x0800u
#define IP_PROTO_ICMP    1u
#define IP_PROTO_UDP     17u

enum net_result {
    NET_OK = 0,
    NET_ERR_INVAL,   /* bad argument / malformed */
    NET_ERR_TOOBIG,  /* payload exceeds the MTU */
    NET_ERR_NOMAC,   /* destination MAC not in the ARP cache yet */
    NET_ERR_FULL     /* a ring/queue was full */
};

struct eth_addr { uint8_t a[ETH_ALEN]; };

typedef uint32_t ipv4_addr; /* host order */
#define IPV4(a, b, c, d) \
    (((ipv4_addr)(a) << 24) | ((ipv4_addr)(b) << 16) | \
     ((ipv4_addr)(c) << 8)  |  (ipv4_addr)(d))

struct net_stats {
    uint64_t rx_frames;
    uint64_t tx_frames;
    uint64_t rx_drops;    /* receive ring full */
    uint64_t arp_requests;/* ARP requests received */
    uint64_t arp_replies; /* ARP replies received */
    uint64_t icmp_echo;   /* ICMP echo requests answered */
    uint64_t udp_rx;      /* UDP datagrams delivered */
    uint64_t bad_csum;    /* packets dropped on checksum failure */
    uint64_t dropped;     /* otherwise unhandled/malformed packets */
};

struct arp_entry { ipv4_addr ip; struct eth_addr mac; int valid; };

/* Capture slots: the simplest possible "application" receive — the most recent
 * datagram of each kind, for the self-test and early bring-up. A real socket
 * layer is a follow-on. */
struct udp_capture {
    int       valid;
    ipv4_addr src_ip;
    uint16_t  src_port;
    uint16_t  dst_port;
    uint16_t  len;
    uint8_t   data[NET_MTU];
};
struct icmp_capture {
    int      valid;
    uint16_t id;
    uint16_t seq;
    uint16_t len;
    uint8_t  data[NET_MTU];
};

struct netif {
    struct eth_addr mac;
    ipv4_addr       ip;
    ipv4_addr       mask;

    void (*tx)(struct netif *nif, const uint8_t *frame, uint32_t len);

    uint8_t  ring[NET_RING][NET_MTU];
    uint16_t ring_len[NET_RING];
    unsigned r_head, r_tail, r_count;

    struct arp_entry   arp[NET_ARP_CACHE];
    struct udp_capture udp_rx;
    struct icmp_capture icmp_rx;
    struct net_stats   stats;
};

/* ---- checksum (RFC1071) ---- */
uint16_t net_checksum(const void *data, uint32_t len);

/* ---- interface setup and the receive loop ---- */
void netif_loopback_init(struct netif *nif, struct eth_addr mac,
                         ipv4_addr ip, ipv4_addr mask);
int  netif_poll(struct netif *nif);      /* process one frame; 1 if any, else 0 */
unsigned netif_poll_all(struct netif *nif); /* drain the ring; returns count */
void net_rx(struct netif *nif, const uint8_t *frame, uint32_t len);

/* ---- ARP ---- */
enum net_result arp_request(struct netif *nif, ipv4_addr target);
int  arp_resolve(struct netif *nif, ipv4_addr ip, struct eth_addr *mac_out); /* 1 if cached */

/* ---- send paths (destination MAC must already be resolved via ARP) ---- */
enum net_result net_send_udp(struct netif *nif, ipv4_addr dst, uint16_t src_port,
                             uint16_t dst_port, const void *data, uint16_t len);
enum net_result net_send_ping(struct netif *nif, ipv4_addr dst, uint16_t id,
                              uint16_t seq, const void *data, uint16_t len);

/* ---- kernel glue (excluded from the host build by NET_HOST_TEST) ---- */
void net_selftest(void); /* prints [NET][SELFTEST] PASS or FAIL */

#endif /* TURRPO_NET_H */
