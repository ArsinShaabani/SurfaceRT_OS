/*
 * SurfaceRT_OS - minimal Ethernet/ARP/IPv4/ICMP/UDP network stack
 *
 * All IPv4 addresses in APIs are host-byte-order u32 and converted at wire
 * boundaries via net_htonl()/net_ntohl().  Includes a built-in loopback
 * interface (lo0, 127.0.0.1/8) so local UDP/ICMP self-tests work anytime.
 */
#include <srtos/net.h>
#include <srtos/kernel.h>
#include <srtos/sched.h>
#include <srtos/clock.h>
#include <srtos/string.h>
#include <srtos/arch.h>

#define ARP_CACHE_SIZE  8
#define ARP_TIMEOUT_MS  60000u
#define UDP_MAX_SOCKETS 8
#define IP_PROTO_ICMP   1
#define IP_PROTO_UDP    17
#define ARP_REQUEST     1
#define ARP_REPLY       2

struct __packed eth_hdr {
    u8 dst[6];
    u8 src[6];
    u16 type;
};

struct __packed arp_pkt {
    u16 htype;
    u16 ptype;
    u8 hlen;
    u8 plen;
    u16 oper;
    u8 sha[6];
    u32 spa;
    u8 tha[6];
    u32 tpa;
};

struct __packed ip_hdr {
    u8 version_ihl;
    u8 tos;
    u16 total_len;
    u16 id;
    u16 frag;
    u8 ttl;
    u8 proto;
    u16 checksum;
    u32 src;
    u32 dst;
};

struct __packed udp_hdr {
    u16 src_port;
    u16 dst_port;
    u16 len;
    u16 checksum;
};

struct __packed icmp_hdr {
    u8 type;
    u8 code;
    u16 checksum;
    u16 id;
    u16 seq;
};

static u32 ip_checksum_sum(const void *data, u32 len)
{
    const u8 *p = (const u8 *)data;
    u32 sum = 0;
    while (len > 1u) {
        sum += ((u32)p[0] << 8) | p[1];
        p += 2;
        len -= 2u;
    }
    if (len) {
        sum += (u32)p[0] << 8;
    }
    return sum;
}

u32 ip_checksum(const void *data, u32 len)
{
    u32 sum = ip_checksum_sum(data, len);
    while (sum >> 16) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    return ~sum & 0xFFFFu;
}

u16 udp_ipv4_checksum(u32 src_ip_host, u32 dst_ip_host, const u8 *udp_pkt,
                      u32 udp_len)
{
    u32 sum = 0;
    u16 res;

    sum += (src_ip_host >> 16) & 0xFFFFu;
    sum += src_ip_host & 0xFFFFu;
    sum += (dst_ip_host >> 16) & 0xFFFFu;
    sum += dst_ip_host & 0xFFFFu;
    sum += 17u; /* IP_PROTO_UDP */
    sum += udp_len & 0xFFFFu;
    sum += ip_checksum_sum(udp_pkt, udp_len);
    while (sum >> 16) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    res = (u16)(~sum & 0xFFFFu);
    return res ? res : 0xFFFFu;
}

const char *ip_to_str(u32 ip, char *buf)
{
    snprintf(buf, 16, "%u.%u.%u.%u", IP_A(ip), IP_B(ip), IP_C(ip), IP_D(ip));
    return buf;
}

u32 ip_from_str(const char *s)
{
    u32 parts[4] = { 0, 0, 0, 0 };
    int i;
    for (i = 0; i < 4 && *s; i++) {
        parts[i] = strtoul(s, (char **)&s, 10);
        if (*s == '.') {
            s++;
        }
    }
    return NET_IPV4_ADDR(parts[0] & 0xFFu, parts[1] & 0xFFu,
                         parts[2] & 0xFFu, parts[3] & 0xFFu);
}

#ifndef SRTOS_HOST

struct arp_entry {
    u32 ip;
    u8 mac[6];
    u64 stamp_ms;
    int valid;
};

struct udp_socket {
    u16 port;
    udp_rx_fn fn;
    void *arg;
    int used;
};

static struct net_device *devices[NET_MAX_DEVS];
static int nr_devices;
static struct arp_entry arp_cache[ARP_CACHE_SIZE];
static struct udp_socket udp_sockets[UDP_MAX_SOCKETS];
static u8 tx_buffer[1600] __aligned(8);
static spinlock_t net_lock = SPINLOCK_INIT;
static u16 g_icmp_id = 0x5352u;
static u16 g_icmp_seq;
static volatile int g_ping_got_reply;
static volatile u16 g_ping_reply_seq;
static struct net_device g_loopback;

static const u8 broadcast_mac[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

static int lo_send(struct net_device *nd, const void *data, u32 len)
{
    net_rx(nd, (const u8 *)data, len);
    return 0;
}

void net_init(void)
{
    memset(devices, 0, sizeof(devices));
    memset(arp_cache, 0, sizeof(arp_cache));
    memset(udp_sockets, 0, sizeof(udp_sockets));
    memset(&g_loopback, 0, sizeof(g_loopback));
    nr_devices = 0;

    strlcpy(g_loopback.name, "lo0", sizeof(g_loopback.name));
    g_loopback.mtu = ETH_MTU;
    g_loopback.ip = NET_IPV4_ADDR(127, 0, 0, 1);
    g_loopback.netmask = NET_IPV4_ADDR(255, 0, 0, 0);
    g_loopback.send = lo_send;
    net_register_device(&g_loopback);
    pr_info("net: stack ready (ARP/IPv4/ICMP/UDP + lo0)\n");
}

int net_register_device(struct net_device *nd)
{
    if (!nd || nr_devices >= NET_MAX_DEVS) {
        return -1;
    }
    if (!nd->mtu) {
        nd->mtu = ETH_MTU;
    }
    nd->up = 1;
    devices[nr_devices++] = nd;
    pr_info("net: %s up, mac %02x:%02x:%02x:%02x:%02x:%02x\n", nd->name,
            nd->mac[0], nd->mac[1], nd->mac[2], nd->mac[3], nd->mac[4], nd->mac[5]);
    return 0;
}

struct net_device *net_get(const char *name)
{
    int i;
    for (i = 0; i < nr_devices; i++) {
        if (!strcmp(devices[i]->name, name)) {
            return devices[i];
        }
    }
    return 0;
}

struct net_device *net_get_index(int idx)
{
    return (idx >= 0 && idx < nr_devices) ? devices[idx] : 0;
}

struct net_device *net_default_dev(void)
{
    int i;
    for (i = 0; i < nr_devices; i++) {
        if (strcmp(devices[i]->name, "lo0") != 0) {
            return devices[i];
        }
    }
    return nr_devices > 0 ? devices[0] : 0;
}

int net_if_count(void)
{
    return nr_devices;
}

void net_set_ip(struct net_device *nd, u32 ip, u32 mask, u32 gw)
{
    char ip_s[16], mask_s[16];
    if (!nd) {
        return;
    }
    nd->ip = ip;
    nd->netmask = mask;
    nd->gateway = gw;
    pr_info("net: %s ip %s/%s\n", nd->name, ip_to_str(ip, ip_s),
            ip_to_str(mask, mask_s));
}

static void arp_cache_store(u32 ip, const u8 *mac)
{
    int i, slot = 0;
    u64 oldest = ~0ull;
    for (i = 0; i < ARP_CACHE_SIZE; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            slot = i;
            goto store;
        }
        if (!arp_cache[i].valid) {
            slot = i;
            goto store;
        }
        if (arp_cache[i].stamp_ms < oldest) {
            oldest = arp_cache[i].stamp_ms;
            slot = i;
        }
    }
store:
    arp_cache[slot].ip = ip;
    memcpy(arp_cache[slot].mac, mac, 6);
    arp_cache[slot].stamp_ms = clock_uptime_ms();
    arp_cache[slot].valid = 1;
}

static int arp_cache_lookup(u32 ip, u8 *mac)
{
    int i;
    for (i = 0; i < ARP_CACHE_SIZE; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            if (clock_uptime_ms() - arp_cache[i].stamp_ms > ARP_TIMEOUT_MS) {
                arp_cache[i].valid = 0;
                return -1;
            }
            memcpy(mac, arp_cache[i].mac, 6);
            return 0;
        }
    }
    return -1;
}

static void eth_send(struct net_device *nd, const u8 *dst, u16 type,
                     const u8 *payload, u32 len)
{
    struct eth_hdr *eh;
    u32 flags;

    if (!nd || !nd->send || len + ETH_HDR_LEN > sizeof(tx_buffer)) {
        return;
    }
    flags = spin_lock_irqsave(&net_lock);
    eh = (struct eth_hdr *)tx_buffer;
    memcpy(eh->dst, dst, 6);
    memcpy(eh->src, nd->mac, 6);
    eh->type = net_htons(type);
    memcpy(tx_buffer + ETH_HDR_LEN, payload, len);
    nd->tx_packets++;
    nd->tx_bytes += len + ETH_HDR_LEN;
    if (nd == &g_loopback) {
        u8 lo_frame[1600];
        u32 total = len + ETH_HDR_LEN;
        memcpy(lo_frame, tx_buffer, total);
        spin_unlock_irqrestore(&net_lock, flags);
        nd->send(nd, lo_frame, total);
        return;
    }
    nd->send(nd, tx_buffer, len + ETH_HDR_LEN);
    spin_unlock_irqrestore(&net_lock, flags);
}

static void arp_send(struct net_device *nd, u16 oper, u32 target_ip,
                     const u8 *target_mac)
{
    struct arp_pkt arp;
    u8 dst[6];

    memset(&arp, 0, sizeof(arp));
    arp.htype = net_htons(1);
    arp.ptype = net_htons(0x0800);
    arp.hlen = 6;
    arp.plen = 4;
    arp.oper = net_htons(oper);
    memcpy(arp.sha, nd->mac, 6);
    arp.spa = net_htonl(nd->ip);
    if (target_mac) {
        memcpy(arp.tha, target_mac, 6);
        memcpy(dst, target_mac, 6);
    } else {
        memcpy(dst, broadcast_mac, 6);
    }
    arp.tpa = net_htonl(target_ip);
    eth_send(nd, dst, 0x0806, (const u8 *)&arp, sizeof(arp));
}

void net_arp_gratuitous(struct net_device *nd)
{
    if (nd && nd->ip) {
        arp_send(nd, ARP_REQUEST, nd->ip, 0);
    }
}

int net_send(struct net_device *nd, const void *data, u32 len)
{
    if (!nd || !nd->send) {
        return -1;
    }
    return nd->send(nd, data, len);
}

static int resolve_mac(struct net_device *nd, u32 dst_ip, u8 *mac)
{
    if (nd == &g_loopback || dst_ip == nd->ip ||
        (dst_ip & 0xFF000000u) == 0x7F000000u) {
        memcpy(mac, nd->mac, 6);
        return 0;
    }
    if (dst_ip == 0xFFFFFFFFu || dst_ip == 0) {
        memcpy(mac, broadcast_mac, 6);
        return 0;
    }
    if ((dst_ip & nd->netmask) != (nd->ip & nd->netmask)) {
        if (!nd->gateway) {
            return -1;
        }
        if (arp_cache_lookup(nd->gateway, mac) == 0) {
            return 0;
        }
        arp_send(nd, ARP_REQUEST, nd->gateway, 0);
        return -1;
    }
    if (arp_cache_lookup(dst_ip, mac) == 0) {
        return 0;
    }
    arp_send(nd, ARP_REQUEST, dst_ip, 0);
    return -1;
}

static struct net_device *route_device(u32 dst_ip)
{
    int d;
    for (d = 0; d < nr_devices; d++) {
        if (devices[d]->up && devices[d]->ip &&
            (devices[d]->ip & devices[d]->netmask) ==
                (dst_ip & devices[d]->netmask)) {
            return devices[d];
        }
    }
    for (d = 0; d < nr_devices; d++) {
        if (devices[d]->up && devices[d] != &g_loopback && devices[d]->ip) {
            return devices[d];
        }
    }
    for (d = 0; d < nr_devices; d++) {
        if (devices[d]->up && devices[d]->send) {
            return devices[d];
        }
    }
    return 0;
}

static void ip_send(struct net_device *nd, u32 dst_ip, u8 proto,
                    const u8 *payload, u32 len)
{
    u8 packet[ETH_MTU];
    struct ip_hdr *ip = (struct ip_hdr *)packet;
    u8 mac[6];
    u32 total = sizeof(*ip) + len;

    if (total > sizeof(packet)) {
        return;
    }
    if (resolve_mac(nd, dst_ip, mac) != 0) {
        nd->tx_errors++;
        return;
    }

    memset(ip, 0, sizeof(*ip));
    ip->version_ihl = 0x45;
    ip->tos = 0;
    ip->total_len = net_htons((u16)total);
    ip->id = net_htons((u16)((u32)clock_uptime_ms() & 0xFFFFu));
    ip->frag = 0;
    ip->ttl = 64;
    ip->proto = proto;
    ip->src = net_htonl(nd->ip);
    ip->dst = net_htonl(dst_ip);
    ip->checksum = 0;
    ip->checksum = net_htons((u16)ip_checksum(ip, sizeof(*ip)));
    memcpy(packet + sizeof(*ip), payload, len);
    eth_send(nd, mac, 0x0800, packet, total);
}

int udp_socket_open(u16 port, udp_rx_fn fn, void *arg)
{
    int i;
    for (i = 0; i < UDP_MAX_SOCKETS; i++) {
        if (udp_sockets[i].used && udp_sockets[i].port == port) {
            udp_sockets[i].fn = fn;
            udp_sockets[i].arg = arg;
            return 0;
        }
    }
    for (i = 0; i < UDP_MAX_SOCKETS; i++) {
        if (!udp_sockets[i].used) {
            udp_sockets[i].used = 1;
            udp_sockets[i].port = port;
            udp_sockets[i].fn = fn;
            udp_sockets[i].arg = arg;
            return 0;
        }
    }
    return -1;
}

void udp_socket_close(u16 port)
{
    int i;
    for (i = 0; i < UDP_MAX_SOCKETS; i++) {
        if (udp_sockets[i].used && udp_sockets[i].port == port) {
            udp_sockets[i].used = 0;
        }
    }
}

int udp_send(u32 dst_ip, u16 dst_port, u16 src_port, const void *data, u32 len)
{
    u8 packet[ETH_MTU];
    struct udp_hdr *udp = (struct udp_hdr *)packet;
    struct net_device *nd = route_device(dst_ip);
    u32 total = sizeof(*udp) + len;

    if (!nd || !len || total > sizeof(packet)) {
        return -1;
    }
    memset(udp, 0, sizeof(*udp));
    udp->src_port = net_htons(src_port);
    udp->dst_port = net_htons(dst_port);
    udp->len = net_htons((u16)total);
    memcpy(packet + sizeof(*udp), data, len);
    udp->checksum = 0;
    udp->checksum = net_htons(udp_ipv4_checksum(nd->ip, dst_ip, packet, total));
    ip_send(nd, dst_ip, IP_PROTO_UDP, packet, total);
    return 0;
}

static void icmp_send_echo_reply(struct net_device *nd, u32 dst_ip,
                                 const u8 *payload, u32 len)
{
    u8 packet[ETH_MTU];
    if (len > sizeof(packet)) {
        return;
    }
    memcpy(packet, payload, len);
    ((struct icmp_hdr *)packet)->type = 0;
    ((struct icmp_hdr *)packet)->checksum = 0;
    ((struct icmp_hdr *)packet)->checksum =
        net_htons((u16)ip_checksum(packet, len));
    ip_send(nd, dst_ip, IP_PROTO_ICMP, packet, len);
}

int icmp_ping(u32 dst_ip, u32 timeout_ms)
{
    struct net_device *nd = route_device(dst_ip);
    u8 pkt[32];
    struct icmp_hdr *icmp = (struct icmp_hdr *)pkt;
    u64 t0, elapsed;

    if (!nd) {
        return -1;
    }
    memset(pkt, 0x53, sizeof(pkt));
    icmp->type = 8;
    icmp->code = 0;
    icmp->id = net_htons(g_icmp_id);
    icmp->seq = net_htons(++g_icmp_seq);
    icmp->checksum = 0;
    icmp->checksum = net_htons((u16)ip_checksum(pkt, sizeof(pkt)));

    g_ping_got_reply = 0;
    g_ping_reply_seq = 0;
    t0 = clock_uptime_us();
    ip_send(nd, dst_ip, IP_PROTO_ICMP, pkt, sizeof(pkt));

    while (!g_ping_got_reply || g_ping_reply_seq != g_icmp_seq) {
        elapsed = (clock_uptime_us() - t0) / 1000ull;
        if (elapsed >= timeout_ms) {
            return -1;
        }
        msleep(1);
    }
    return (int)((clock_uptime_us() - t0) / 1000ull);
}

static void ip_input(struct net_device *nd, const u8 *data, u32 len)
{
    const struct ip_hdr *ip = (const struct ip_hdr *)data;
    u32 ihl = (ip->version_ihl & 0x0Fu) * 4u;
    u32 total = net_ntohs(ip->total_len);
    u32 src_ip = net_ntohl(ip->src);
    u32 dst_ip = net_ntohl(ip->dst);
    u8 proto = ip->proto;

    if ((ip->version_ihl >> 4) != 4 || ihl < 20 || total < ihl || total > len) {
        nd->rx_dropped++;
        return;
    }
    if (ip_checksum(data, ihl) != 0) {
        nd->rx_dropped++;
        return;
    }
    if (dst_ip != nd->ip && dst_ip != 0xFFFFFFFFu &&
        !((dst_ip & nd->netmask) == (nd->ip & nd->netmask) &&
          (dst_ip | nd->netmask) == 0xFFFFFFFFu)) {
        nd->rx_dropped++;
        return;
    }

    if (proto == IP_PROTO_UDP) {
        const struct udp_hdr *udp = (const struct udp_hdr *)(data + ihl);
        u32 ulen = net_ntohs(udp->len);
        u16 dport = net_ntohs(udp->dst_port);
        u16 sport = net_ntohs(udp->src_port);
        int i;
        if (ulen < sizeof(*udp) || ihl + ulen > total) {
            nd->rx_dropped++;
            return;
        }
        for (i = 0; i < UDP_MAX_SOCKETS; i++) {
            if (udp_sockets[i].used && udp_sockets[i].port == dport) {
                if (udp_sockets[i].fn) {
                    udp_sockets[i].fn(src_ip, sport,
                                      data + ihl + sizeof(*udp),
                                      ulen - sizeof(*udp), udp_sockets[i].arg);
                }
                return;
            }
        }
        nd->rx_dropped++;
    } else if (proto == IP_PROTO_ICMP) {
        const struct icmp_hdr *icmp = (const struct icmp_hdr *)(data + ihl);
        if (total >= ihl + 8u) {
            if (icmp->type == 8) {
                icmp_send_echo_reply(nd, src_ip, data + ihl, total - ihl);
            } else if (icmp->type == 0 && net_ntohs(icmp->id) == g_icmp_id) {
                g_ping_reply_seq = net_ntohs(icmp->seq);
                g_ping_got_reply = 1;
            }
        }
    }
}

static void arp_input(struct net_device *nd, const u8 *data, u32 len)
{
    const struct arp_pkt *arp = (const struct arp_pkt *)data;
    u16 oper;
    u32 spa, tpa;

    if (len < sizeof(*arp)) {
        return;
    }
    oper = net_ntohs(arp->oper);
    spa = net_ntohl(arp->spa);
    tpa = net_ntohl(arp->tpa);
    arp_cache_store(spa, arp->sha);

    if (oper == ARP_REQUEST && nd->ip && tpa == nd->ip) {
        arp_send(nd, ARP_REPLY, spa, arp->sha);
    }
}

void net_rx(struct net_device *nd, const u8 *frame, u32 len)
{
    const struct eth_hdr *eh = (const struct eth_hdr *)frame;
    u16 type;

    if (!nd || len < ETH_HDR_LEN) {
        return;
    }
    nd->rx_packets++;
    nd->rx_bytes += len;
    if (nd != &g_loopback && !memcmp(eh->src, nd->mac, 6)) {
        return;
    }
    if (nd != &g_loopback && memcmp(eh->dst, nd->mac, 6) &&
        memcmp(eh->dst, broadcast_mac, 6)) {
        nd->rx_dropped++;
        return;
    }
    type = net_ntohs(eh->type);
    if (type == 0x0800) {
        ip_input(nd, frame + ETH_HDR_LEN, len - ETH_HDR_LEN);
    } else if (type == 0x0806) {
        arp_input(nd, frame + ETH_HDR_LEN, len - ETH_HDR_LEN);
    }
}

void net_dump(void)
{
    int i;
    char buf[16];
    printk("  IF       MAC                IP              RX/TX\n");
    for (i = 0; i < nr_devices; i++) {
        struct net_device *nd = devices[i];
        printk("  %-8s %02x:%02x:%02x:%02x:%02x:%02x  %-15s %u/%u\n", nd->name,
               nd->mac[0], nd->mac[1], nd->mac[2], nd->mac[3], nd->mac[4],
               nd->mac[5], ip_to_str(nd->ip, buf), nd->rx_packets,
               nd->tx_packets);
    }
}

void net_thread_main(void *arg)
{
    int i;
    int dhcp_kicked = 0;

    (void)arg;
    for (;;) {
        msleep(1000);
        if (!dhcp_kicked) {
            for (i = 0; i < nr_devices; i++) {
                if (devices[i] != &g_loopback && devices[i]->send) {
                    dhcp_start(devices[i]);
                    dhcp_kicked = 1;
                    break;
                }
            }
        }
        dhcp_tick();
    }
}

#endif /* !SRTOS_HOST */
