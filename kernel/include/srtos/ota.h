/* SurfaceRT_OS - Wireless Kernel & Module OTA Protocol (UDP 47780) */
#ifndef SRTOS_OTA_H
#define SRTOS_OTA_H

#include <srtos/types.h>

#define OTA_MAGIC       0x41544F53u /* "SOTA" */
#define OTA_PORT        47780u
#define OTA_MAX_IMAGE   (4u * 1024u * 1024u) /* 4 MiB max kernel/module */

enum ota_msg_type {
    OTA_T_HELLO  = 1,
    OTA_T_CHUNK  = 2,
    OTA_T_COMMIT = 3,
    OTA_T_REBOOT = 4,
    OTA_T_ACK    = 10,
    OTA_T_ERR    = 11,
};

struct __packed ota_hdr {
    u32 magic;
    u8 type;
    u8 status;
    u16 data_len;
    u32 seq;
    u32 offset;
};

struct __packed ota_hello_payload {
    u32 total_size;
    u32 expected_crc32;
    char target_path[48];
};

struct ota_state {
    int active;
    int verified;
    u32 total_size;
    u32 received;
    u32 expected_crc32;
    u32 actual_crc32;
    u32 last_seq;
    char target_path[64];
    char status_msg[96];
    u8 *buf;
    u32 buf_cap;
};

u32 ota_crc32(const void *data, u32 len);
int ota_validate_elf32_arm(const u8 *buf, u32 len);
void ota_state_init(struct ota_state *st, u8 *buf, u32 cap);
int ota_handle_packet(struct ota_state *st, const u8 *pkt, u32 len,
                      u8 *reply, u32 reply_cap, int *commit_ready);

void ota_service_start(void);
void app_ota_register(void);

#endif /* SRTOS_OTA_H */
