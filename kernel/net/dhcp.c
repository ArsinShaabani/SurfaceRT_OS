/*
 * SurfaceRT_OS - DHCP client (RFC 2131 subset, wire-endianness clean)
 */
#include <srtos/net.h>
#include <srtos/kernel.h>
#include <srtos/clock.h>
#include <srtos/string.h>

#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67
#define DHCP_MAGIC       0x63825363u
#define DHCP_DISCOVER    1
#define DHCP_OFFER       2
#define DHCP_REQUEST     3
#define DHCP_ACK         5
#define DHCP_NAK         6
#define RETRY_MS         4000

struct __packed dhcp_msg {
    u8 op, htype, hlen, hops;
    u32 xid;
    u16 secs, flags;
    u32 ciaddr, yiaddr, siaddr, giaddr;
    u8 chaddr[16];
    u8 sname[64];
    u8 file[128];
    u32 magic;
    u8 options[312];
};

enum dhcp_state {
    DHCP_IDLE = 0,
    DHCP_SELECTING,
    DHCP_REQUESTING,
    DHCP_BOUND,
    DHCP_FAILED,
};

static struct {
    enum dhcp_state state;
    struct net_device *nd;
    u32 xid;
    u32 offered_ip;
    u32 server_ip;
    u32 mask;
    u32 router;
    u32 dns;
    u32 lease;
    u64 sent_ms;
    u32 attempts;
} D;

int dhcp_is_bound(void)
{
    return D.state == DHCP_BOUND;
}

static void dhcp_send(u8 type)
{
    struct dhcp_msg *m;
    u8 buf[sizeof(struct dhcp_msg)];
    u32 opt = 0, len;

    memset(buf, 0, sizeof(buf));
    m = (struct dhcp_msg *)buf;
    m->op = 1;
    m->htype = 1;
    m->hlen = 6;
    m->xid = net_htonl(D.xid);
    m->flags = net_htons(0x8000u); /* broadcast reply flag */
    memcpy(m->chaddr, D.nd->mac, 6);
    m->magic = net_htonl(DHCP_MAGIC);

    m->options[opt++] = 53;
    m->options[opt++] = 1;
    m->options[opt++] = type;
    m->options[opt++] = 55;
    m->options[opt++] = 4;
    m->options[opt++] = 1;
    m->options[opt++] = 3;
    m->options[opt++] = 6;
    m->options[opt++] = 15;
    m->options[opt++] = 12;
    m->options[opt++] = 4;
    m->options[opt++] = 's';
    m->options[opt++] = 'r';
    m->options[opt++] = 't';
    m->options[opt++] = 'o';
    if (type == DHCP_REQUEST && D.offered_ip) {
        u32 req_ip = net_htonl(D.offered_ip);
        u32 srv_ip = net_htonl(D.server_ip);
        m->options[opt++] = 50;
        m->options[opt++] = 4;
        memcpy(&m->options[opt], &req_ip, 4);
        opt += 4;
        m->options[opt++] = 54;
        m->options[opt++] = 4;
        memcpy(&m->options[opt], &srv_ip, 4);
        opt += 4;
    }
    m->options[opt++] = 255;

    len = (u32)(sizeof(struct dhcp_msg) - sizeof(m->options)) + opt;
    udp_send(0xFFFFFFFFu, DHCP_SERVER_PORT, DHCP_CLIENT_PORT, buf, len);
    D.sent_ms = clock_uptime_ms();
}

static u32 opt_u32(const u8 *opt, u32 len)
{
    u32 v = 0;
    if (len >= 4) {
        memcpy(&v, opt, 4);
        return net_ntohl(v);
    }
    return 0;
}

static void dhcp_rx(u32 src_ip, u16 src_port, const u8 *data, u32 len, void *arg)
{
    const struct dhcp_msg *m = (const struct dhcp_msg *)data;
    const u8 *opt;
    u32 pos, opt_len;
    u8 msg_type = 0;

    (void)src_ip;
    (void)src_port;
    (void)arg;
    if (len < 240 || m->op != 2 || net_ntohl(m->xid) != D.xid ||
        net_ntohl(m->magic) != DHCP_MAGIC) {
        return;
    }
    opt = m->options;
    opt_len = len - (u32)((const u8 *)m->options - data);
    for (pos = 0; pos < opt_len;) {
        u8 code = opt[pos];
        u8 olen;
        if (code == 0) {
            pos++;
            continue;
        }
        if (code == 255) {
            break;
        }
        if (pos + 1 >= opt_len) {
            break;
        }
        olen = opt[pos + 1];
        if (pos + 2 + olen > opt_len) {
            break;
        }
        switch (code) {
        case 53:
            if (olen >= 1) {
                msg_type = opt[pos + 2];
            }
            break;
        case 1:
            D.mask = opt_u32(opt + pos + 2, olen);
            break;
        case 3:
            D.router = opt_u32(opt + pos + 2, olen);
            break;
        case 6:
            D.dns = opt_u32(opt + pos + 2, olen);
            break;
        case 51:
            D.lease = opt_u32(opt + pos + 2, olen);
            break;
        case 54:
            D.server_ip = opt_u32(opt + pos + 2, olen);
            break;
        default:
            break;
        }
        pos += 2 + olen;
    }

    if (msg_type == DHCP_OFFER && D.state == DHCP_SELECTING) {
        D.offered_ip = net_ntohl(m->yiaddr);
        D.state = DHCP_REQUESTING;
        dhcp_send(DHCP_REQUEST);
    } else if (msg_type == DHCP_ACK && D.state == DHCP_REQUESTING) {
        char ip_buf[16], srv_buf[16];
        u32 ip = net_ntohl(m->yiaddr);
        if (!D.mask) {
            D.mask = NET_IPV4_ADDR(255, 255, 255, 0);
        }
        net_set_ip(D.nd, ip, D.mask, D.router);
        D.state = DHCP_BOUND;
        pr_info("dhcp: bound to %s (server %s, lease %u s)\n",
                ip_to_str(ip, ip_buf), ip_to_str(D.server_ip, srv_buf), D.lease);
        net_arp_gratuitous(D.nd);
    } else if (msg_type == DHCP_NAK) {
        pr_warn("dhcp: request rejected, restarting\n");
        D.state = DHCP_SELECTING;
        dhcp_send(DHCP_DISCOVER);
    }
}

void dhcp_start(struct net_device *nd)
{
    if (!nd) {
        return;
    }
    memset(&D, 0, sizeof(D));
    D.nd = nd;
    D.xid = (u32)((clock_uptime_ms() * 2654435761u) ^ 0x5A5A1234u);
    D.state = DHCP_SELECTING;
    if (udp_socket_open(DHCP_CLIENT_PORT, dhcp_rx, 0) != 0) {
        pr_err("dhcp: cannot bind port %u\n", DHCP_CLIENT_PORT);
        return;
    }
    pr_info("dhcp: discovering on %s (xid 0x%08x)\n", nd->name, D.xid);
    dhcp_send(DHCP_DISCOVER);
}

void dhcp_tick(void)
{
    if (D.state == DHCP_IDLE || D.state == DHCP_BOUND ||
        D.state == DHCP_FAILED || !D.nd) {
        return;
    }
    if (clock_uptime_ms() - D.sent_ms < RETRY_MS) {
        return;
    }
    if (++D.attempts > 6) {
        pr_warn("dhcp: no server, falling back to link-local 169.254.1.10\n");
        net_set_ip(D.nd, NET_IPV4_ADDR(169, 254, 1, 10),
                   NET_IPV4_ADDR(255, 255, 0, 0), 0);
        D.state = DHCP_FAILED;
        return;
    }
    if (D.state == DHCP_REQUESTING) {
        dhcp_send(DHCP_REQUEST);
    } else {
        dhcp_send(DHCP_DISCOVER);
    }
}
