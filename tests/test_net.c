/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "net.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>

static int g_checks;
static int g_failures;

#define CHECK(cond, msg)                                                   \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            printf("  FAIL (line %d): %s\n", __LINE__, (msg));             \
        }                                                                  \
    } while (0)

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr32(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t *p)
{ return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

static const struct eth_addr NIF_MAC = { { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 } };
static const struct eth_addr REMOTE_MAC = { { 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff } };
#define NIF_IP    IPV4(10, 0, 0, 2)
#define REMOTE_IP IPV4(10, 0, 0, 9)

static void test_checksum(void)
{
    printf("[test] RFC1071 checksum vectors\n");
    /* Classic IPv4 header example; checksum field zeroed. */
    uint8_t ip[20] = {
        0x45,0x00,0x00,0x73, 0x00,0x00,0x40,0x00, 0x40,0x11,0x00,0x00,
        0xc0,0xa8,0x00,0x01, 0xc0,0xa8,0x00,0xc7
    };
    CHECK(net_checksum(ip, 20) == 0xb861, "known IP header checksum");
    /* With the checksum written in, the header verifies to zero. */
    wr16(ip + 10, 0xb861);
    CHECK(net_checksum(ip, 20) == 0x0000, "valid header verifies to zero");
    /* Odd length is handled (last byte in the high half). */
    uint8_t odd[3] = { 0x00, 0x01, 0xf2 };
    uint16_t c = net_checksum(odd, 3);
    CHECK(c == (uint16_t)~(0x0001 + 0xf200), "odd-length checksum");
}

static void test_loopback_arp(void)
{
    printf("[test] loopback ARP resolve of our own address\n");
    static struct netif nif;
    netif_loopback_init(&nif, NIF_MAC, NIF_IP, IPV4(255,255,255,0));

    struct eth_addr m;
    CHECK(arp_resolve(&nif, NIF_IP, &m) == 0, "not cached initially");
    CHECK(arp_request(&nif, NIF_IP) == NET_OK, "arp request sent");
    netif_poll_all(&nif);
    CHECK(arp_resolve(&nif, NIF_IP, &m) == 1, "cached after reply");
    CHECK(memcmp(m.a, NIF_MAC.a, 6) == 0, "resolves to our MAC");
    CHECK(nif.stats.arp_requests == 1, "one request seen");
    CHECK(nif.stats.arp_replies == 1, "one reply seen");
}

static void test_loopback_ping(void)
{
    printf("[test] loopback ICMP echo (ping self)\n");
    static struct netif nif;
    netif_loopback_init(&nif, NIF_MAC, NIF_IP, IPV4(255,255,255,0));
    arp_request(&nif, NIF_IP); netif_poll_all(&nif);

    const char payload[] = "ping-data-123";
    uint16_t pl = (uint16_t)(sizeof payload - 1);
    CHECK(net_send_ping(&nif, NIF_IP, 0xABCD, 42, payload, pl) == NET_OK, "ping sent");
    netif_poll_all(&nif);
    CHECK(nif.icmp_rx.valid, "echo reply captured");
    CHECK(nif.icmp_rx.id == 0xABCD && nif.icmp_rx.seq == 42, "id/seq echoed");
    CHECK(nif.icmp_rx.len == pl && memcmp(nif.icmp_rx.data, payload, pl) == 0, "payload echoed");
    CHECK(nif.stats.icmp_echo == 1, "one echo answered");
}

static void test_loopback_udp(void)
{
    printf("[test] loopback UDP datagram to self\n");
    static struct netif nif;
    netif_loopback_init(&nif, NIF_MAC, NIF_IP, IPV4(255,255,255,0));
    arp_request(&nif, NIF_IP); netif_poll_all(&nif);

    const char d[] = "datagram-payload";
    uint16_t dl = (uint16_t)(sizeof d - 1);
    CHECK(net_send_udp(&nif, NIF_IP, 5000, 53, d, dl) == NET_OK, "udp sent");
    netif_poll_all(&nif);
    CHECK(nif.udp_rx.valid, "datagram delivered");
    CHECK(nif.udp_rx.src_port == 5000 && nif.udp_rx.dst_port == 53, "ports preserved");
    CHECK(nif.udp_rx.src_ip == NIF_IP, "source address preserved");
    CHECK(nif.udp_rx.len == dl && memcmp(nif.udp_rx.data, d, dl) == 0, "payload delivered");
    CHECK(nif.stats.udp_rx == 1, "one datagram counted");
}

static void test_send_errors(void)
{
    printf("[test] send error paths (unresolved MAC, too big)\n");
    static struct netif nif;
    netif_loopback_init(&nif, NIF_MAC, NIF_IP, IPV4(255,255,255,0));
    /* No ARP entry for a foreign address yet. */
    char one = 'x';
    CHECK(net_send_udp(&nif, REMOTE_IP, 1, 2, &one, 1) == NET_ERR_NOMAC, "udp needs resolved MAC");
    CHECK(net_send_ping(&nif, REMOTE_IP, 1, 1, &one, 1) == NET_ERR_NOMAC, "ping needs resolved MAC");

    /* Oversized payloads are rejected before any transmit. */
    static uint8_t big[2000];
    CHECK(net_send_udp(&nif, NIF_IP, 1, 2, big, sizeof big) == NET_ERR_TOOBIG, "udp too big");
    CHECK(net_send_ping(&nif, NIF_IP, 1, 1, big, sizeof big) == NET_ERR_TOOBIG, "ping too big");
}

/* Build a complete remote->nif UDP frame using only net_checksum, to drive the
 * receive path with a real peer and cross-check the builder. Returns frame len. */
static uint32_t build_peer_udp(uint8_t *f, uint16_t sport, uint16_t dport,
                               const void *data, uint16_t len)
{
    /* Ethernet */
    memcpy(f, NIF_MAC.a, 6);
    memcpy(f + 6, REMOTE_MAC.a, 6);
    wr16(f + 12, ETHERTYPE_IPV4);
    uint8_t *ip = f + 14;
    uint16_t ulen = (uint16_t)(8 + len);
    uint16_t total = (uint16_t)(20 + ulen);
    /* IPv4 */
    ip[0] = 0x45; ip[1] = 0; wr16(ip + 2, total); wr16(ip + 4, 0); wr16(ip + 6, 0);
    ip[8] = 64; ip[9] = IP_PROTO_UDP; wr16(ip + 10, 0);
    wr32(ip + 12, REMOTE_IP); wr32(ip + 16, NIF_IP);
    wr16(ip + 10, net_checksum(ip, 20));
    /* UDP */
    uint8_t *udp = ip + 20;
    wr16(udp + 0, sport); wr16(udp + 2, dport); wr16(udp + 4, ulen); wr16(udp + 6, 0);
    memcpy(udp + 8, data, len);
    /* UDP checksum over pseudo-header + segment (contiguous temp buffer). */
    uint8_t tmp[12 + 1600];
    wr32(tmp, REMOTE_IP); wr32(tmp + 4, NIF_IP);
    tmp[8] = 0; tmp[9] = IP_PROTO_UDP; wr16(tmp + 10, ulen);
    memcpy(tmp + 12, udp, ulen);
    uint16_t c = net_checksum(tmp, 12 + ulen);
    if (c == 0) c = 0xffff;
    wr16(udp + 6, c);
    return 14 + total;
}

static void test_receive_from_peer(void)
{
    printf("[test] receive a hand-built peer UDP frame; checksum rejection\n");
    static struct netif nif;
    netif_loopback_init(&nif, NIF_MAC, NIF_IP, IPV4(255,255,255,0));

    uint8_t f[1700];
    const char d[] = "from-the-wire";
    uint16_t dl = (uint16_t)(sizeof d - 1);
    uint32_t flen = build_peer_udp(f, 1111, 2222, d, dl);

    net_rx(&nif, f, flen);
    CHECK(nif.udp_rx.valid, "peer datagram delivered");
    CHECK(nif.udp_rx.src_ip == REMOTE_IP, "peer source address");
    CHECK(nif.udp_rx.src_port == 1111 && nif.udp_rx.dst_port == 2222, "peer ports");
    CHECK(nif.udp_rx.len == dl && memcmp(nif.udp_rx.data, d, dl) == 0, "peer payload");

    /* Corrupt a byte in the IP header: the frame must be dropped on checksum. */
    uint64_t bad0 = nif.stats.bad_csum;
    nif.udp_rx.valid = 0;
    f[14 + 8] ^= 0xff; /* flip TTL */
    net_rx(&nif, f, flen);
    CHECK(nif.stats.bad_csum == bad0 + 1, "bad IP checksum counted");
    CHECK(!nif.udp_rx.valid, "corrupt frame not delivered");

    /* Rebuild clean, then corrupt UDP payload: UDP checksum must reject it. */
    flen = build_peer_udp(f, 1111, 2222, d, dl);
    uint64_t bad1 = nif.stats.bad_csum;
    f[14 + 20 + 8] ^= 0xff; /* flip first payload byte */
    net_rx(&nif, f, flen);
    CHECK(nif.stats.bad_csum == bad1 + 1, "bad UDP checksum counted");
}

static void test_peer_arp_reply(void)
{
    printf("[test] answer an ARP request from a peer with a correct reply\n");
    static struct netif nif;
    netif_loopback_init(&nif, NIF_MAC, NIF_IP, IPV4(255,255,255,0));

    /* Broadcast ARP request: who has NIF_IP? tell REMOTE. */
    uint8_t f[64];
    memset(f, 0xff, 6);                 /* broadcast dst */
    memcpy(f + 6, REMOTE_MAC.a, 6);
    wr16(f + 12, ETHERTYPE_ARP);
    uint8_t *a = f + 14;
    wr16(a + 0, 1); wr16(a + 2, ETHERTYPE_IPV4); a[4] = 6; a[5] = 4; wr16(a + 6, 1);
    memcpy(a + 8, REMOTE_MAC.a, 6); wr32(a + 14, REMOTE_IP);
    memset(a + 18, 0, 6);               /* target hw unknown */
    wr32(a + 24, NIF_IP);

    unsigned before = nif.r_count;
    net_rx(&nif, f, 14 + 28);
    /* We learned the peer and queued exactly one reply frame (loopback ring). */
    struct eth_addr m;
    CHECK(arp_resolve(&nif, REMOTE_IP, &m) == 1 && memcmp(m.a, REMOTE_MAC.a, 6) == 0, "learned peer MAC");
    CHECK(nif.r_count == before + 1, "a reply frame was transmitted");

    const uint8_t *rep = nif.ring[nif.r_head];
    CHECK(memcmp(rep, REMOTE_MAC.a, 6) == 0, "reply addressed to the peer");
    CHECK(memcmp(rep + 6, NIF_MAC.a, 6) == 0, "reply from our MAC");
    CHECK(rd16(rep + 12) == ETHERTYPE_ARP, "reply is ARP");
    const uint8_t *ra = rep + 14;
    CHECK(rd16(ra + 6) == 2, "opcode is reply");
    CHECK(rd32(ra + 14) == NIF_IP, "sender proto is us");
    CHECK(rd32(ra + 24) == REMOTE_IP, "target proto is the peer");
    CHECK(nif.stats.arp_requests == 1, "one request accounted");
}

static void test_malformed(void)
{
    printf("[test] malformed/short and foreign frames are dropped\n");
    static struct netif nif;
    netif_loopback_init(&nif, NIF_MAC, NIF_IP, IPV4(255,255,255,0));

    uint8_t f[20] = {0};
    net_rx(&nif, f, 8);                 /* shorter than an Ethernet header */
    CHECK(nif.stats.dropped >= 1, "runt frame dropped");

    /* A frame addressed to a different unicast MAC is ignored. */
    uint64_t drop0 = nif.stats.dropped;
    memset(f, 0x11, 6);                 /* some other dst MAC */
    memcpy(f + 6, REMOTE_MAC.a, 6);
    wr16(f + 12, ETHERTYPE_IPV4);
    net_rx(&nif, f, 14);
    CHECK(nif.stats.dropped == drop0 + 1, "foreign-addressed frame dropped");
}

int main(void)
{
    test_checksum();
    test_loopback_arp();
    test_loopback_ping();
    test_loopback_udp();
    test_send_errors();
    test_receive_from_peer();
    test_peer_arp_reply();
    test_malformed();

    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures) { printf("RESULT: FAIL\n"); return 1; }
    printf("RESULT: PASS\n");
    return 0;
}
