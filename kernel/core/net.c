/*
 *  Copyright (C) 2026 Turrpo (turrpo.com)
 */

#include "net.h"

/* ---- small freestanding helpers ---- */

static void net_memcpy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
}

static void net_memset(void *dst, uint8_t v, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    while (n--) *d++ = v;
}

static int eth_eq(const uint8_t *a, const uint8_t *b)
{
    for (int i = 0; i < ETH_ALEN; ++i) if (a[i] != b[i]) return 0;
    return 1;
}

static int eth_is_bcast(const uint8_t *m)
{
    for (int i = 0; i < ETH_ALEN; ++i) if (m[i] != 0xff) return 0;
    return 1;
}

/* Big-endian field accessors (endianness-independent). */
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t *p)
{ return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr32(uint8_t *p, uint32_t v)
{ p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* ---- checksum (RFC1071) ---- */

static uint32_t csum_accum(const uint8_t *d, uint32_t len, uint32_t sum)
{
    uint32_t i = 0;
    for (; i + 1 < len; i += 2)
        sum += (uint32_t)(((uint32_t)d[i] << 8) | d[i + 1]);
    if (i < len)
        sum += (uint32_t)((uint32_t)d[i] << 8); /* last odd byte in the high half */
    return sum;
}

static uint16_t csum_fold(uint32_t sum)
{
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (uint16_t)(~sum & 0xffff);
}

uint16_t net_checksum(const void *data, uint32_t len)
{
    return csum_fold(csum_accum((const uint8_t *)data, len, 0));
}

/* ---- receive ring ---- */

static int ring_push(struct netif *nif, const uint8_t *frame, uint32_t len)
{
    if (len > NET_MTU) return 0;
    if (nif->r_count >= NET_RING) { nif->stats.rx_drops++; return 0; }
    unsigned slot = nif->r_tail;
    net_memcpy(nif->ring[slot], frame, len);
    nif->ring_len[slot] = (uint16_t)len;
    nif->r_tail = (nif->r_tail + 1) % NET_RING;
    nif->r_count++;
    return 1;
}

int netif_poll(struct netif *nif)
{
    if (!nif || nif->r_count == 0) return 0;
    unsigned slot = nif->r_head;
    uint32_t len = nif->ring_len[slot];
    uint8_t buf[NET_MTU];
    net_memcpy(buf, nif->ring[slot], len); /* copy out: net_rx may enqueue */
    nif->r_head = (nif->r_head + 1) % NET_RING;
    nif->r_count--;
    net_rx(nif, buf, len);
    return 1;
}

unsigned netif_poll_all(struct netif *nif)
{
    unsigned n = 0, cap = 256; /* bound in case a handler keeps enqueuing */
    while (cap-- && netif_poll(nif)) n++;
    return n;
}

/* ---- Ethernet output ---- */

static enum net_result eth_output(struct netif *nif, const struct eth_addr *dst,
                                  uint16_t ethertype, const uint8_t *payload,
                                  uint32_t plen)
{
    if (14 + plen > NET_MTU) return NET_ERR_TOOBIG;
    uint8_t frame[NET_MTU];
    net_memcpy(frame, dst->a, ETH_ALEN);
    net_memcpy(frame + 6, nif->mac.a, ETH_ALEN);
    wr16(frame + 12, ethertype);
    net_memcpy(frame + 14, payload, plen);
    if (nif->tx) nif->tx(nif, frame, 14 + plen);
    return NET_OK;
}

/* ---- ARP ---- */

static void arp_insert(struct netif *nif, ipv4_addr ip, const struct eth_addr *mac)
{
    for (int i = 0; i < NET_ARP_CACHE; ++i)
        if (nif->arp[i].valid && nif->arp[i].ip == ip) {
            nif->arp[i].mac = *mac; return;
        }
    for (int i = 0; i < NET_ARP_CACHE; ++i)
        if (!nif->arp[i].valid) {
            nif->arp[i].ip = ip; nif->arp[i].mac = *mac; nif->arp[i].valid = 1; return;
        }
    nif->arp[0].ip = ip; nif->arp[0].mac = *mac; nif->arp[0].valid = 1; /* simple evict */
}

int arp_resolve(struct netif *nif, ipv4_addr ip, struct eth_addr *mac_out)
{
    for (int i = 0; i < NET_ARP_CACHE; ++i)
        if (nif->arp[i].valid && nif->arp[i].ip == ip) {
            if (mac_out) *mac_out = nif->arp[i].mac;
            return 1;
        }
    return 0;
}

static enum net_result arp_send(struct netif *nif, uint16_t oper,
                                const struct eth_addr *target_mac, ipv4_addr target_ip)
{
    uint8_t p[28];
    wr16(p + 0, 1);                 /* htype: Ethernet */
    wr16(p + 2, ETHERTYPE_IPV4);    /* ptype: IPv4 */
    p[4] = ETH_ALEN; p[5] = 4;      /* hlen, plen */
    wr16(p + 6, oper);
    net_memcpy(p + 8, nif->mac.a, ETH_ALEN); /* sender hw */
    wr32(p + 14, nif->ip);                   /* sender proto */
    net_memcpy(p + 18, target_mac->a, ETH_ALEN); /* target hw */
    wr32(p + 24, target_ip);                 /* target proto */
    return eth_output(nif, target_mac, ETHERTYPE_ARP, p, sizeof p);
}

enum net_result arp_request(struct netif *nif, ipv4_addr target)
{
    struct eth_addr bcast; net_memset(bcast.a, 0xff, ETH_ALEN);
    return arp_send(nif, 1 /* request */, &bcast, target);
}

static void arp_input(struct netif *nif, const uint8_t *p, uint32_t len)
{
    if (len < 28) { nif->stats.dropped++; return; }
    if (rd16(p + 2) != ETHERTYPE_IPV4 || p[4] != ETH_ALEN || p[5] != 4) {
        nif->stats.dropped++; return;
    }
    uint16_t oper = rd16(p + 6);
    struct eth_addr sha; net_memcpy(sha.a, p + 8, ETH_ALEN);
    ipv4_addr spa = rd32(p + 14);
    ipv4_addr tpa = rd32(p + 24);

    arp_insert(nif, spa, &sha); /* learn the sender */

    if (oper == 1) {            /* request */
        nif->stats.arp_requests++;
        if (tpa == nif->ip)
            arp_send(nif, 2 /* reply */, &sha, spa);
    } else if (oper == 2) {     /* reply */
        nif->stats.arp_replies++;
    } else {
        nif->stats.dropped++;
    }
}

/* ---- IPv4 ---- */

static enum net_result ip_output(struct netif *nif, ipv4_addr dst, uint8_t proto,
                                 const uint8_t *payload, uint16_t plen)
{
    struct eth_addr dmac;
    if (!arp_resolve(nif, dst, &dmac)) return NET_ERR_NOMAC;
    uint32_t total = 20u + plen;
    if (total > NET_MTU - 14u) return NET_ERR_TOOBIG;

    uint8_t pkt[NET_MTU - 14];
    pkt[0] = 0x45;             /* version 4, IHL 5 */
    pkt[1] = 0;                /* DSCP/ECN */
    wr16(pkt + 2, (uint16_t)total);
    wr16(pkt + 4, 0);          /* id */
    wr16(pkt + 6, 0);          /* flags/fragment */
    pkt[8] = 64;               /* TTL */
    pkt[9] = proto;
    wr16(pkt + 10, 0);         /* checksum placeholder */
    wr32(pkt + 12, nif->ip);
    wr32(pkt + 16, dst);
    wr16(pkt + 10, net_checksum(pkt, 20));
    net_memcpy(pkt + 20, payload, plen);
    return eth_output(nif, &dmac, ETHERTYPE_IPV4, pkt, total);
}

static void icmp_input(struct netif *nif, ipv4_addr src, const uint8_t *p, uint32_t plen)
{
    if (plen < 8) { nif->stats.dropped++; return; }
    if (net_checksum(p, plen) != 0) { nif->stats.bad_csum++; return; }

    uint8_t type = p[0];
    uint16_t id = rd16(p + 4), seq = rd16(p + 6);
    const uint8_t *data = p + 8;
    uint32_t dlen = plen - 8;
    if (dlen > NET_MTU) dlen = NET_MTU;

    if (type == 8) {            /* echo request -> reply */
        uint8_t icmp[NET_MTU];
        icmp[0] = 0; icmp[1] = 0; /* echo reply */
        wr16(icmp + 2, 0);
        wr16(icmp + 4, id); wr16(icmp + 6, seq);
        net_memcpy(icmp + 8, data, dlen);
        wr16(icmp + 2, net_checksum(icmp, 8 + dlen));
        if (ip_output(nif, src, IP_PROTO_ICMP, icmp, (uint16_t)(8 + dlen)) == NET_OK)
            nif->stats.icmp_echo++;
    } else if (type == 0) {     /* echo reply -> capture */
        nif->icmp_rx.valid = 1;
        nif->icmp_rx.id = id;
        nif->icmp_rx.seq = seq;
        nif->icmp_rx.len = (uint16_t)dlen;
        net_memcpy(nif->icmp_rx.data, data, dlen);
    } else {
        nif->stats.dropped++;
    }
}

static void udp_input(struct netif *nif, ipv4_addr src, const uint8_t *p, uint32_t plen)
{
    if (plen < 8) { nif->stats.dropped++; return; }
    uint16_t sport = rd16(p + 0), dport = rd16(p + 2);
    uint16_t ulen = rd16(p + 4);
    uint16_t csum = rd16(p + 6);
    if (ulen < 8 || ulen > plen) { nif->stats.dropped++; return; }

    if (csum != 0) {            /* 0 means "no checksum" */
        uint8_t ph[12];
        wr32(ph, src); wr32(ph + 4, nif->ip);
        ph[8] = 0; ph[9] = IP_PROTO_UDP; wr16(ph + 10, ulen);
        uint32_t sum = csum_accum(ph, 12, 0);
        sum = csum_accum(p, ulen, sum);
        if (csum_fold(sum) != 0) { nif->stats.bad_csum++; return; }
    }

    uint32_t dlen = ulen - 8u;
    if (dlen > NET_MTU) dlen = NET_MTU;
    nif->udp_rx.valid = 1;
    nif->udp_rx.src_ip = src;
    nif->udp_rx.src_port = sport;
    nif->udp_rx.dst_port = dport;
    nif->udp_rx.len = (uint16_t)dlen;
    net_memcpy(nif->udp_rx.data, p + 8, dlen);
    nif->stats.udp_rx++;
}

static void ip_input(struct netif *nif, const uint8_t *p, uint32_t len)
{
    if (len < 20) { nif->stats.dropped++; return; }
    if ((p[0] >> 4) != 4) { nif->stats.dropped++; return; }
    uint32_t ihl = (p[0] & 0x0f) * 4u;
    if (ihl < 20 || ihl > len) { nif->stats.dropped++; return; }
    if (net_checksum(p, ihl) != 0) { nif->stats.bad_csum++; return; }

    uint16_t total = rd16(p + 2);
    if (total < ihl || total > len) { nif->stats.dropped++; return; }
    uint8_t proto = p[9];
    ipv4_addr src = rd32(p + 12), dst = rd32(p + 16);

    if (dst != nif->ip) { nif->stats.dropped++; return; } /* not addressed to us */

    const uint8_t *payload = p + ihl;
    uint32_t plen = total - ihl;
    if (proto == IP_PROTO_ICMP)      icmp_input(nif, src, payload, plen);
    else if (proto == IP_PROTO_UDP)  udp_input(nif, src, payload, plen);
    else                             nif->stats.dropped++;
}

/* ---- receive dispatch ---- */

void net_rx(struct netif *nif, const uint8_t *frame, uint32_t len)
{
    nif->stats.rx_frames++;
    if (len < 14) { nif->stats.dropped++; return; }
    if (!(eth_eq(frame, nif->mac.a) || eth_is_bcast(frame))) {
        nif->stats.dropped++; return; /* not for this interface */
    }
    uint16_t ethertype = rd16(frame + 12);
    const uint8_t *payload = frame + 14;
    uint32_t plen = len - 14;
    if (ethertype == ETHERTYPE_ARP)       arp_input(nif, payload, plen);
    else if (ethertype == ETHERTYPE_IPV4) ip_input(nif, payload, plen);
    else                                  nif->stats.dropped++;
}

/* ---- send paths ---- */

enum net_result net_send_ping(struct netif *nif, ipv4_addr dst, uint16_t id,
                              uint16_t seq, const void *data, uint16_t len)
{
    if (8u + len > NET_MTU - 14u - 20u) return NET_ERR_TOOBIG;
    uint8_t icmp[NET_MTU];
    icmp[0] = 8; icmp[1] = 0;      /* echo request */
    wr16(icmp + 2, 0);
    wr16(icmp + 4, id); wr16(icmp + 6, seq);
    net_memcpy(icmp + 8, data, len);
    wr16(icmp + 2, net_checksum(icmp, 8u + len));
    return ip_output(nif, dst, IP_PROTO_ICMP, icmp, (uint16_t)(8u + len));
}

enum net_result net_send_udp(struct netif *nif, ipv4_addr dst, uint16_t src_port,
                             uint16_t dst_port, const void *data, uint16_t len)
{
    uint16_t ulen = (uint16_t)(8u + len);
    if (8u + len > NET_MTU - 14u - 20u) return NET_ERR_TOOBIG;
    uint8_t seg[NET_MTU];
    wr16(seg + 0, src_port);
    wr16(seg + 2, dst_port);
    wr16(seg + 4, ulen);
    wr16(seg + 6, 0);
    net_memcpy(seg + 8, data, len);

    uint8_t ph[12];
    wr32(ph, nif->ip); wr32(ph + 4, dst);
    ph[8] = 0; ph[9] = IP_PROTO_UDP; wr16(ph + 10, ulen);
    uint32_t sum = csum_accum(ph, 12, 0);
    sum = csum_accum(seg, ulen, sum);
    uint16_t c = csum_fold(sum);
    if (c == 0) c = 0xffff;        /* 0 is reserved to mean "no checksum" */
    wr16(seg + 6, c);

    return ip_output(nif, dst, IP_PROTO_UDP, seg, ulen);
}

/* ---- loopback interface ---- */

static void loopback_tx(struct netif *nif, const uint8_t *frame, uint32_t len)
{
    nif->stats.tx_frames++;
    ring_push(nif, frame, len); /* loopback: output is fed back to input */
}

void netif_loopback_init(struct netif *nif, struct eth_addr mac,
                         ipv4_addr ip, ipv4_addr mask)
{
    net_memset(nif, 0, sizeof *nif);
    nif->mac = mac;
    nif->ip = ip;
    nif->mask = mask;
    nif->tx = loopback_tx;
}

/* ===================================================================== */
/* Kernel glue: a loopback self-test (ARP resolve, ping self, UDP self).   */
/* Excluded from the host unit-test build by NET_HOST_TEST.                */
/* ===================================================================== */
#ifndef NET_HOST_TEST

#include "serial.h"

static struct netif g_nif;

static void put_dec(uint64_t v)
{
    char buf[21];
    unsigned i = 20;
    buf[20] = '\0';
    if (v == 0) { serial_write("0"); return; }
    while (v) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    serial_write(&buf[i]);
}

static int glue_eq(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i) if (a[i] != b[i]) return 0;
    return 1;
}

void net_selftest(void)
{
    struct eth_addr mac = { { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 } };
    netif_loopback_init(&g_nif, mac, IPV4(10, 0, 0, 2), IPV4(255, 255, 255, 0));

    int ok = 1;

    /* ARP: resolve our own IP over loopback. */
    struct eth_addr m;
    if (arp_resolve(&g_nif, g_nif.ip, &m)) ok = 0;      /* not cached yet */
    if (arp_request(&g_nif, g_nif.ip) != NET_OK) ok = 0;
    netif_poll_all(&g_nif);
    if (!arp_resolve(&g_nif, g_nif.ip, &m)) ok = 0;     /* now cached */
    if (!glue_eq(m.a, g_nif.mac.a, ETH_ALEN)) ok = 0;
    if (!ok) { serial_write("[NET][SELFTEST] FAIL: ARP resolve\r\n"); return; }

    /* ICMP: ping ourselves; expect the echo reply captured. */
    const char ping[] = "turrpo-echo-payload";
    uint16_t pl = (uint16_t)(sizeof ping - 1);
    if (net_send_ping(&g_nif, g_nif.ip, 0x1234, 1, ping, pl) != NET_OK) ok = 0;
    netif_poll_all(&g_nif);
    if (!g_nif.icmp_rx.valid || g_nif.icmp_rx.id != 0x1234 || g_nif.icmp_rx.seq != 1) ok = 0;
    if (g_nif.icmp_rx.len != pl || !glue_eq(g_nif.icmp_rx.data, (const uint8_t *)ping, pl)) ok = 0;
    if (!ok) { serial_write("[NET][SELFTEST] FAIL: ICMP echo\r\n"); return; }

    /* UDP: send a datagram to ourselves; expect it delivered with the ports. */
    const char dgram[] = "hello over udp/ip/ethernet";
    uint16_t dl = (uint16_t)(sizeof dgram - 1);
    if (net_send_udp(&g_nif, g_nif.ip, 4000, 7, dgram, dl) != NET_OK) ok = 0;
    netif_poll_all(&g_nif);
    if (!g_nif.udp_rx.valid || g_nif.udp_rx.src_port != 4000 || g_nif.udp_rx.dst_port != 7) ok = 0;
    if (g_nif.udp_rx.len != dl || !glue_eq(g_nif.udp_rx.data, (const uint8_t *)dgram, dl)) ok = 0;
    if (g_nif.udp_rx.src_ip != g_nif.ip) ok = 0;
    if (!ok) { serial_write("[NET][SELFTEST] FAIL: UDP datagram\r\n"); return; }

    serial_write("[NET][SELFTEST] PASS: lo up 10.0.0.2, arp ok, ping id=0x1234 echoed, udp :4000->:7, frames rx=");
    put_dec(g_nif.stats.rx_frames);
    serial_write(" tx=");
    put_dec(g_nif.stats.tx_frames);
    serial_write("\r\n");
}

#endif /* NET_HOST_TEST */
