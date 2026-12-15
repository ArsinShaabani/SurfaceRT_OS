/*
 * SurfaceRT_OS - Wireless Kernel & Module OTA Updater (UDP 47780)
 *
 * Portable core (ota_crc32, ota_validate_elf32_arm, ota_handle_packet) is
 * compiled into both the ARM kernel and the host unit tests so corruption
 * protection is 100% verified before ever touching /SRTOS/KERNEL.ELF.
 */
#include <srtos/ota.h>
#include <srtos/string.h>
#ifndef SRTOS_HOST
#include <srtos/app.h>
#include <srtos/kernel.h>
#include <srtos/mm.h>
#include <srtos/net.h>
#include <srtos/vfs.h>
#include <srtos/fb.h>
#include <srtos/input.h>
#include <srtos/pmic.h>
#include <srtos/svc.h>
#endif

u32 ota_crc32(const void *data, u32 len)
{
    const u8 *p = (const u8 *)data;
    u32 crc = 0xFFFFFFFFu;
    u32 i;
    int b;
    for (i = 0; i < len; i++) {
        crc ^= p[i];
        for (b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (u32)(-(s32)(crc & 1u)));
        }
    }
    return ~crc;
}

int ota_validate_elf32_arm(const u8 *buf, u32 len)
{
    u16 e_machine;
    if (!buf || len < 52u) {
        return -1;
    }
    if (buf[0] != 0x7Fu || buf[1] != 'E' || buf[2] != 'L' || buf[3] != 'F') {
        return -1;
    }
    if (buf[4] != 1u || buf[5] != 1u) { /* ELFCLASS32 + ELFDATA2LSB */
        return -1;
    }
    e_machine = (u16)buf[18] | ((u16)buf[19] << 8);
    if (e_machine != 40u) { /* EM_ARM = 40 */
        return -1;
    }
    return 0;
}

void ota_state_init(struct ota_state *st, u8 *buf, u32 cap)
{
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->buf = buf;
    st->buf_cap = cap;
    strlcpy(st->target_path, "/srtos/kernel.elf", sizeof(st->target_path));
    strlcpy(st->status_msg, "Listening on UDP 47780 (ready for OTA push)",
            sizeof(st->status_msg));
}

static int make_reply(u8 *reply, u32 cap, u8 type, u8 status, u32 seq, u32 off)
{
    struct ota_hdr h;
    if (!reply || cap < sizeof(h)) {
        return -1;
    }
    memset(&h, 0, sizeof(h));
    h.magic = OTA_MAGIC;
    h.type = type;
    h.status = status;
    h.seq = seq;
    h.offset = off;
    memcpy(reply, &h, sizeof(h));
    return (int)sizeof(h);
}

static int ends_with_ci(const char *s, const char *suf)
{
    size_t sl = strlen(s), fl = strlen(suf), i;
    if (sl < fl) return 0;
    for (i = 0; i < fl; i++) {
        char a = s[sl - fl + i], b = suf[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

int ota_handle_packet(struct ota_state *st, const u8 *pkt, u32 len,
                      u8 *reply, u32 reply_cap, int *commit_ready)
{
    struct ota_hdr h;
    if (commit_ready) *commit_ready = 0;
    if (!st || !pkt || len < sizeof(h)) {
        return -1;
    }
    memcpy(&h, pkt, sizeof(h));
    if (h.magic != OTA_MAGIC) {
        return -1;
    }
    if (sizeof(h) + h.data_len > len) {
        return make_reply(reply, reply_cap, OTA_T_ERR, 1, h.seq, h.offset);
    }

    if (h.type == OTA_T_HELLO) {
        struct ota_hello_payload hp;
        if (h.data_len < sizeof(hp)) {
            return make_reply(reply, reply_cap, OTA_T_ERR, 2, h.seq, 0);
        }
        memcpy(&hp, pkt + sizeof(h), sizeof(hp));
        if (hp.total_size == 0 || hp.total_size > st->buf_cap || !st->buf) {
            strlcpy(st->status_msg, "OTA rejected: image too large for staging buffer",
                    sizeof(st->status_msg));
            return make_reply(reply, reply_cap, OTA_T_ERR, 3, h.seq, st->buf_cap);
        }
        st->active = 1;
        st->verified = 0;
        st->total_size = hp.total_size;
        st->received = 0;
        st->expected_crc32 = hp.expected_crc32;
        st->actual_crc32 = 0;
        st->last_seq = h.seq;
        hp.target_path[sizeof(hp.target_path) - 1] = 0;
        if (hp.target_path[0] == '/') {
            strlcpy(st->target_path, hp.target_path, sizeof(st->target_path));
        } else {
            strlcpy(st->target_path, "/srtos/kernel.elf", sizeof(st->target_path));
        }
        snprintf(st->status_msg, sizeof(st->status_msg),
                 "Receiving %s (%u bytes)...", st->target_path, st->total_size);
        return make_reply(reply, reply_cap, OTA_T_ACK, 0, h.seq, 0);
    }

    if (h.type == OTA_T_CHUNK) {
        if (!st->active || !st->buf || h.offset + h.data_len > st->total_size) {
            return make_reply(reply, reply_cap, OTA_T_ERR, 4, h.seq, h.offset);
        }
        memcpy(st->buf + h.offset, pkt + sizeof(h), h.data_len);
        if (h.offset + h.data_len > st->received) {
            st->received = h.offset + h.data_len;
        }
        st->last_seq = h.seq;
        return make_reply(reply, reply_cap, OTA_T_ACK, 0, h.seq, st->received);
    }

    if (h.type == OTA_T_COMMIT) {
        if (!st->active || !st->buf || st->received < st->total_size) {
            strlcpy(st->status_msg, "OTA commit failed: incomplete transfer",
                    sizeof(st->status_msg));
            return make_reply(reply, reply_cap, OTA_T_ERR, 5, h.seq, st->received);
        }
        st->actual_crc32 = ota_crc32(st->buf, st->total_size);
        if (st->actual_crc32 != st->expected_crc32) {
            snprintf(st->status_msg, sizeof(st->status_msg),
                     "CRC32 MISMATCH! got %08x want %08x",
                     st->actual_crc32, st->expected_crc32);
            return make_reply(reply, reply_cap, OTA_T_ERR, 6, h.seq, st->actual_crc32);
        }
        if (ends_with_ci(st->target_path, ".elf") ||
            ends_with_ci(st->target_path, ".svc")) {
            if (ota_validate_elf32_arm(st->buf, st->total_size) != 0) {
                strlcpy(st->status_msg, "REJECTED: invalid ELF32/ARM header!",
                        sizeof(st->status_msg));
                return make_reply(reply, reply_cap, OTA_T_ERR, 7, h.seq, 0);
            }
        }
        st->verified = 1;
        st->active = 0;
        snprintf(st->status_msg, sizeof(st->status_msg),
                 "VERIFIED CRC32=%08x (%u bytes) -> ready!",
                 st->actual_crc32, st->total_size);
        if (commit_ready) *commit_ready = 1;
        return make_reply(reply, reply_cap, OTA_T_ACK, 0, h.seq, st->actual_crc32);
    }

    if (h.type == OTA_T_REBOOT) {
        return make_reply(reply, reply_cap, OTA_T_ACK, 0, h.seq, 0);
    }

    return make_reply(reply, reply_cap, OTA_T_ERR, 9, h.seq, 0);
}

#ifndef SRTOS_HOST

static struct ota_state g_ota;
static int g_ota_started;
static int g_ota_written;

static void ota_udp_rx(u32 src_ip, u16 src_port, const u8 *data, u32 len, void *arg)
{
    u8 reply[32];
    int commit_ready = 0;
    int rlen;
    (void)arg;

    if (len >= sizeof(struct ota_hdr)) {
        const struct ota_hdr *h = (const struct ota_hdr *)data;
        if (h->magic == OTA_MAGIC && h->type == OTA_T_REBOOT && g_ota_written) {
            rlen = make_reply(reply, sizeof(reply), OTA_T_ACK, 0, h->seq, 0);
            if (rlen > 0) {
                udp_send(src_ip, src_port, OTA_PORT, reply, (u32)rlen);
            }
            pr_info("ota: reboot requested by host\n");
            pmic_reboot();
            return;
        }
    }

    rlen = ota_handle_packet(&g_ota, data, len, reply, sizeof(reply), &commit_ready);
    if (commit_ready) {
        if (vfs_write_file(g_ota.target_path, g_ota.buf, g_ota.total_size) == 0) {
            g_ota_written = 1;
            snprintf(g_ota.status_msg, sizeof(g_ota.status_msg),
                     "INSTALLED %s (%u B, CRC %08x) - Tap REBOOT!",
                     g_ota.target_path, g_ota.total_size, g_ota.actual_crc32);
            pr_info("ota: %s\n", g_ota.status_msg);
        } else {
            snprintf(g_ota.status_msg, sizeof(g_ota.status_msg),
                     "VFS write failed for %s (check mount)", g_ota.target_path);
            rlen = make_reply(reply, sizeof(reply), OTA_T_ERR, 8, g_ota.last_seq, 0);
        }
    }
    if (rlen > 0) {
        udp_send(src_ip, src_port, OTA_PORT, reply, (u32)rlen);
    }
    app_request_redraw();
}

void ota_service_start(void)
{
    if (g_ota_started) {
        return;
    }
    /* Reserve 2 MiB staging buffer from PMM (fits full KERNEL.ELF with room to spare) */
    {
        u32 pages = (2u * 1024u * 1024u) / PAGE_SIZE;
        u8 *buf = (u8 *)pmm_alloc_pages(pages);
        ota_state_init(&g_ota, buf, buf ? (pages * PAGE_SIZE) : 0u);
    }
    if (udp_socket_open(OTA_PORT, ota_udp_rx, 0) == 0) {
        g_ota_started = 1;
        pr_info("ota: wireless kernel updater listening on UDP %u\n", OTA_PORT);
    }
}

/* ------------------------------------------- Modular App: Wi-Fi OTA --- */
static void ota_draw(void)
{
    char line[128], ip[16] = "0.0.0.0";
    struct net_device *nd = net_default_dev();
    int pct = 0;
    u32 y = 96;

    if (nd && nd->ip) {
        ip_to_str(nd->ip, ip);
    }
    if (g_ota.total_size > 0) {
        pct = (int)((g_ota.received * 100u) / g_ota.total_size);
        if (pct > 100) pct = 100;
    }

    ui_draw_app_chrome("Wi-Fi Kernel OTA Updater",
                       "CRC32 + ELF32/ARM verified wireless flashing",
                       0x002ECC71,
                       "Push from PC: py host/srdisplay/ota_push.py --host <ip> build/kernel/KERNEL.ELF");

    snprintf(line, sizeof(line), "Listener   : UDP %s:%u (%s)",
             ip, OTA_PORT, g_ota_started ? "ACTIVE" : "stopped");
    fb_draw_text(36, y, line, 0x0060F0B0, 0, 2); y += 36;

    snprintf(line, sizeof(line), "Target     : %s", g_ota.target_path);
    fb_draw_text(36, y, line, 0x00FFFFFF, 0, 2); y += 36;

    snprintf(line, sizeof(line), "Status     : %s", g_ota.status_msg);
    fb_draw_text(36, y, line, 0x0080E0FF, 0, 2); y += 44;

    fb_draw_bar(36, y, 520, 32, pct, 0x002ECC71, 0x00162432);
    snprintf(line, sizeof(line), "%d%% (%u / %u bytes)",
             pct, g_ota.received, g_ota.total_size);
    fb_draw_text(576, y + 8, line, 0x00FFFFFF, 0, 2); y += 64;

    fb_draw_text(36, y, "PC Command (no USB flash needed!):", 0x00B0C8E0, 0, 2); y += 30;
    snprintf(line, sizeof(line), "  py host/srdisplay/ota_push.py --host %s build/kernel/KERNEL.ELF", ip);
    fb_draw_text(36, y, line, 0x00FFE080, 0, 2); y += 54;

    if (g_ota_written) {
        fb_draw_box(36, y, 280, 54, 0x002ECC71, 0x00143C24);
        fb_draw_text(56, y + 18, "REBOOT INTO NEW KERNEL", 0x00FFFFFF, 0, 2);
    }
}

static void ota_touch(u16 x, u16 y, int pressed, u8 gesture)
{
    if (gesture == TOUCH_GESTURE_EDGE_BACK ||
        (!pressed && ui_hit_rect(x, y, 12, 12, 112, 40))) {
        app_return_home();
        return;
    }
    if (!pressed && g_ota_written && ui_hit_rect(x, y, 36, 340, 280, 64)) {
        pmic_reboot();
    }
}

static void ota_button(u8 hw_btn)
{
    if (hw_btn == HW_BTN_WINDOWS) {
        app_return_home();
    }
}

static const struct srt_app g_app_ota = {
    .id = "ota",
    .title = "Wi-Fi Kernel OTA",
    .subtitle = "Update OS Over Wi-Fi (UDP 47780)",
    .badge = "OTA",
    .accent = 0x002ECC71,
    .on_draw = ota_draw,
    .on_touch = ota_touch,
    .on_button = ota_button,
};

void app_ota_register(void)
{
    app_register(&g_app_ota);
}

#endif /* !SRTOS_HOST */
