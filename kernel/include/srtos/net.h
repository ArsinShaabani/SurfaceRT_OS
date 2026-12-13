/* SurfaceRT_OS - minimal network stack (host-order u32 IPv4 + wire bswap) */
#ifndef SRTOS_NET_H
#define SRTOS_NET_H

#include <srtos/types.h>
#include <srtos/list.h>
#include <srtos/irq.h>

#define ETH_ALEN    6
#define ETH_HDR_LEN 14
#define ETH_MTU     1500
#define NET_MAX_DEVS 4

/* Host-order 32-bit IPv4 address: 192.168.1.50 == 0xC0A80132.
 * Converted to big-endian wire order via net_htonl() at packet boundaries. */
#define NET_IPV4_ADDR(a, b, c, d) \
    (((u32)(a) << 24) | ((u32)(b) << 16) | ((u32)(c) << 8) | (u32)(d))
#define IP_A(ip) (((u32)(ip) >> 24) & 0xFFu)
#define IP_B(ip) (((u32)(ip) >> 16) & 0xFFu)
#define IP_C(ip) (((u32)(ip) >> 8) & 0xFFu)
#define IP_D(ip) ((u32)(ip) & 0xFFu)

static inline u16 net_htons(u16 v)
{
    return (u16)((v >> 8) | (v << 8));
}
#define net_ntohs(v) net_htons(v)

static inline u32 net_htonl(u32 v)
{
    return ((v & 0xFF000000u) >> 24) | ((v & 0x00FF0000u) >> 8) |
           ((v & 0x0000FF00u) << 8) | ((v & 0x000000FFu) << 24);
}
#define net_ntohl(v) net_htonl(v)

struct net_device {
    char name[12];
    u8 mac[ETH_ALEN];
    int mtu;
    int up;
    u32 ip;
    u32 netmask;
    u32 gateway;
    u32 dns;
    void *priv;
    int (*send)(struct net_device *nd, const void *data, u32 len);
    u32 rx_packets, tx_packets, rx_bytes, tx_bytes, rx_dropped, tx_errors;
    struct list_head node;
};

struct net_frame {
    const u8 *data;
    u32 len;
};

void net_init(void);
int net_register_device(struct net_device *nd);
struct net_device *net_get(const char *name);
struct net_device *net_get_index(int idx);
struct net_device *net_default_dev(void);
int net_if_count(void);
void net_rx(struct net_device *nd, const u8 *frame, u32 len);
int net_send(struct net_device *nd, const void *data, u32 len);
void net_set_ip(struct net_device *nd, u32 ip, u32 mask, u32 gw);
void net_dump(void);

typedef void (*udp_rx_fn)(u32 src_ip, u16 src_port, const u8 *data, u32 len,
                          void *arg);
int udp_socket_open(u16 port, udp_rx_fn fn, void *arg);
void udp_socket_close(u16 port);
int udp_send(u32 dst_ip, u16 dst_port, u16 src_port, const void *data, u32 len);

int icmp_ping(u32 dst_ip, u32 timeout_ms);
u16 udp_ipv4_checksum(u32 src_ip_host, u32 dst_ip_host, const u8 *udp_pkt,
                      u32 udp_len);
u32 ip_checksum(const void *data, u32 len);
const char *ip_to_str(u32 ip, char *buf);
u32 ip_from_str(const char *s);

void net_arp_gratuitous(struct net_device *nd);
void dhcp_start(struct net_device *nd);
int dhcp_is_bound(void);
void dhcp_tick(void);

#endif
