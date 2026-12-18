/*
 * SurfaceRT_OS - Wireless ROM Drop Receiver (UDP Port 47780)
 *
 * Lets the user beam .nes, .gb, .gbc, .rom, .ch8, or text files wirelessly
 * from PC or Phone (via host/srdisplay/rom_drop.py --web) straight into
 * /ROMS/ on the Surface 2 with CRC32 verification — zero USB stick removal!
 */
#include <srtos/types.h>
#include <srtos/ota.h>
#include <srtos/string.h>
#ifndef SRTOS_HOST
#include <srtos/app.h>
#include <srtos/net.h>
#include <srtos/vfs.h>
#include <srtos/audio.h>
#include <srtos/kernel.h>
#endif

#define ROMDROP_PORT       47780u
#define ROMDROP_MAGIC      0x50444D52u /* "RMDP" */
#define ROMDROP_MAX_SIZE   (384u * 1024u)

#define RD_OP_BEGIN        1u
#define RD_OP_CHUNK        2u
#define RD_OP_COMMIT       3u
#define RD_OP_ACK          4u
#define RD_OP_ERR          5u

struct __packed rd_hdr {
    u32 magic;
    u8  op;
    u8  flags;
    u16 data_len;
    u32 offset;
    u32 total_or_crc;
};

/* Portable Wake-on-LAN Magic Packet builder (6x 0xFF + 16x MAC = 102 bytes) */
u32 wol_build_magic_packet(const u8 mac[6], u8 out[102])
{
    if (!mac || !out) return 0;
    for (u32 i = 0; i < 6u; i++) out[i] = 0xFFu;
    for (u32 i = 0; i < 16u; i++) {
        memcpy(out + 6u + i * 6u, mac, 6u);
    }
    return 102u;
}

#ifndef SRTOS_HOST

static u8 g_rd_buf[ROMDROP_MAX_SIZE];
static char g_rd_name[48];
static u32 g_rd_total;
static u32 g_rd_crc;
static u32 g_rd_rx_bytes;
static int g_rd_active;
static u32 g_rd_files_ok;
static char g_rd_last_file[48] = "none";

static void sanitize_name(const char *src, u32 len, char *dst, size_t cap)
{
    size_t j = 0;
    for (u32 i = 0; i < len && src[i] && j + 1 < cap; i++) {
        char c = src[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-') {
            dst[j++] = c;
        }
    }
    if (j == 0) strlcpy(dst, "UPLOAD.NES", cap);
    else dst[j] = 0;
}

static void rd_send_reply(u32 dst_ip, u16 dst_port, u8 op, u32 arg)
{
    struct rd_hdr r;
    r.magic = ROMDROP_MAGIC;
    r.op = op;
    r.flags = 0;
    r.data_len = 0;
    r.offset = arg;
    r.total_or_crc = g_rd_files_ok;
    (void)udp_send(dst_ip, dst_port, ROMDROP_PORT, &r, sizeof(r));
}

static void romdrop_rx(u32 src_ip, u16 src_port, const u8 *data, u32 len, void *arg)
{
    (void)arg;
    if (!data || len < sizeof(struct rd_hdr)) return;
    const struct rd_hdr *h = (const struct rd_hdr *)data;
    if (h->magic != ROMDROP_MAGIC) return;
    const u8 *payload = data + sizeof(struct rd_hdr);
    u32 plen = len - (u32)sizeof(struct rd_hdr);
    if (h->data_len < plen) plen = h->data_len;

    if (h->op == RD_OP_BEGIN) {
        if (h->offset == 0 || h->offset > ROMDROP_MAX_SIZE) {
            rd_send_reply(src_ip, src_port, RD_OP_ERR, 1);
            return;
        }
        sanitize_name((const char *)payload, plen, g_rd_name, sizeof(g_rd_name));
        g_rd_total = h->offset;
        g_rd_crc = h->total_or_crc;
        g_rd_rx_bytes = 0;
        g_rd_active = 1;
        rd_send_reply(src_ip, src_port, RD_OP_ACK, 0);
    } else if (h->op == RD_OP_CHUNK && g_rd_active) {
        if (h->offset + plen <= g_rd_total) {
            memcpy(g_rd_buf + h->offset, payload, plen);
            g_rd_rx_bytes += plen;
            rd_send_reply(src_ip, src_port, RD_OP_ACK, h->offset);
        }
    } else if (h->op == RD_OP_COMMIT && g_rd_active) {
        u32 calc = ota_crc32(g_rd_buf, g_rd_total);
        g_rd_active = 0;
        if (calc != g_rd_crc) {
            rd_send_reply(src_ip, src_port, RD_OP_ERR, 2);
            return;
        }
        char path[96];
        snprintf(path, sizeof(path), "/ROMS/%s", g_rd_name);
        if (vfs_write_file(path, g_rd_buf, g_rd_total) == 0) {
            g_rd_files_ok++;
            strlcpy(g_rd_last_file, g_rd_name, sizeof(g_rd_last_file));
            audio_play_sfx(SFX_POWERUP);
            pr_info("romdrop: saved %s (%u B, CRC %08x)\n", path, g_rd_total, calc);
            rd_send_reply(src_ip, src_port, RD_OP_ACK, g_rd_total);
        } else {
            rd_send_reply(src_ip, src_port, RD_OP_ERR, 3);
        }
    }
}

void romdrop_init(void)
{
    static int started;
    if (started) return;
    started = 1;
    (void)udp_socket_open(ROMDROP_PORT, romdrop_rx, 0);
}

void romdrop_status_str(char *buf, size_t cap)
{
    snprintf(buf, cap, "UDP :%u ACTIVE | Received: %u file(s) | Last: %s",
             ROMDROP_PORT, g_rd_files_ok, g_rd_last_file);
}

#endif /* !SRTOS_HOST */
