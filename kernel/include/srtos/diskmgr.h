/*
 * SurfaceRT_OS - Windows-style Disk Manager GPT / MBR Partition Parser
 *
 * Portable C99 (runs both on ARM Surface 2 kernel and in host unit tests).
 */
#ifndef SRTOS_DISKMGR_H
#define SRTOS_DISKMGR_H

#include <srtos/types.h>

#define DISKMGR_MAX_PARTS 16

enum disk_scheme {
    DISK_SCHEME_RAW = 0,
    DISK_SCHEME_MBR = 1,
    DISK_SCHEME_GPT = 2,
};

struct disk_part_info {
    int valid;
    u32 index;            /* 1-based partition number */
    u64 start_lba;
    u64 end_lba;
    u64 sectors;
    u32 size_mib;
    char type_label[24];  /* e.g. "EFI System", "NTFS/Basic", "Linux Data" */
    char name[36];        /* GPT UTF-16LE name decoded to ASCII */
    u32 color;            /* UI bar color (0x00RRGGBB) */
};

struct disk_layout {
    enum disk_scheme scheme;
    u64 total_sectors;
    u32 block_size;
    u32 part_count;
    u32 gpt_header_ok;
    struct disk_part_info parts[DISKMGR_MAX_PARTS];
};

/* Parse LBA 0 (MBR, 512B), LBA 1 (GPT Header, 512B), and LBA 2..5 (first 16 GPT entries, 2048B) */
int diskmgr_parse_sectors(const u8 *lba0_mbr, const u8 *lba1_gpt,
                          const u8 *gpt_entries, u32 entries_bytes,
                          u64 total_sectors, u32 block_size,
                          struct disk_layout *out);

#endif /* SRTOS_DISKMGR_H */
