/*
 * SurfaceRT_OS - Portable MBR & GPT Partition Table Parser
 *
 * Decodes real GPT ("EFI PART") and Legacy MBR partition tables into
 * structured partition info for WinSuite's Windows-style Disk Manager.
 */
#include <srtos/diskmgr.h>
#include <srtos/string.h>

static u16 rd_le16(const u8 *p)
{
    return (u16)((u16)p[0] | ((u16)p[1] << 8));
}

static u32 rd_le32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u64 rd_le64(const u8 *p)
{
    return (u64)rd_le32(p) | ((u64)rd_le32(p + 4) << 32);
}

static int is_zero_guid(const u8 g[16])
{
    for (int i = 0; i < 16; i++) {
        if (g[i] != 0) return 0;
    }
    return 1;
}

static void classify_gpt_guid(const u8 g[16], char label[24], u32 *color)
{
    /* Well-known GPT Partition Type GUIDs (mixed-endian on-disk byte order) */
    static const u8 guid_esp[16] = {
        0x28,0x73,0x2A,0xC1, 0x1F,0xF8, 0xD2,0x11,
        0xBA,0x4B, 0x00,0xA0,0xC9,0x3E,0xC9,0x3B
    };
    static const u8 guid_ms_basic[16] = {
        0xA2,0xA0,0xD0,0xEB, 0xE5,0xB9, 0x33,0x44,
        0x87,0xC0, 0x68,0xB6,0xB7,0x26,0x99,0xC7
    };
    static const u8 guid_ms_res[16] = {
        0x16,0xE3,0xC9,0xE3, 0x5C,0x0B, 0xB8,0x4D,
        0x81,0x7D, 0xF9,0x2D,0xF0,0x02,0x15,0xAE
    };
    static const u8 guid_win_rec[16] = {
        0xA4,0xBB,0x94,0xDE, 0xD1,0x06, 0x40,0x4D,
        0xA1,0x6A, 0xBF,0xD5,0x01,0x79,0xD6,0xAC
    };
    static const u8 guid_linux[16] = {
        0xAF,0x3D,0xC6,0x0F, 0x83,0x84, 0x72,0x47,
        0x8E,0x79, 0x3D,0x69,0xD8,0x47,0x7D,0xE4
    };

    if (memcmp(g, guid_esp, 16) == 0) {
        strlcpy(label, "EFI System (FAT32)", 24);
        *color = 0x0010B981u; /* Emerald */
    } else if (memcmp(g, guid_ms_basic, 16) == 0) {
        strlcpy(label, "Windows NTFS/FAT", 24);
        *color = 0x003B82F6u; /* Windows Blue */
    } else if (memcmp(g, guid_ms_res, 16) == 0) {
        strlcpy(label, "MS Reserved (MSR)", 24);
        *color = 0x00F59E0Bu; /* Amber */
    } else if (memcmp(g, guid_win_rec, 16) == 0) {
        strlcpy(label, "Windows Recovery", 24);
        *color = 0x00A855F7u; /* Purple */
    } else if (memcmp(g, guid_linux, 16) == 0) {
        strlcpy(label, "SRTOS / Linux Data", 24);
        *color = 0x0006B6D4u; /* Cyan */
    } else {
        strlcpy(label, "GPT Partition", 24);
        *color = 0x0064748Bu; /* Slate */
    }
}

static void decode_utf16le_ascii(const u8 *src, char *dst, u32 max_chars)
{
    u32 i;
    for (i = 0; i < max_chars - 1u; i++) {
        u16 ch = rd_le16(src + i * 2u);
        if (ch == 0) break;
        dst[i] = (ch >= 32u && ch < 127u) ? (char)ch : '?';
    }
    dst[i] = 0;
}

int diskmgr_parse_sectors(const u8 *lba0_mbr, const u8 *lba1_gpt,
                          const u8 *gpt_entries, u32 entries_bytes,
                          u64 total_sectors, u32 block_size,
                          struct disk_layout *out)
{
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    out->total_sectors = total_sectors;
    out->block_size = block_size ? block_size : 512u;

    /* 1. Check GPT Header at LBA 1 ("EFI PART") */
    if (lba1_gpt && memcmp(lba1_gpt, "EFI PART", 8) == 0) {
        u32 num_entries = rd_le32(lba1_gpt + 80);
        u32 entry_size  = rd_le32(lba1_gpt + 84);
        if (entry_size < 128u) entry_size = 128u;

        out->scheme = DISK_SCHEME_GPT;
        out->gpt_header_ok = 1;

        if (gpt_entries && entries_bytes >= entry_size) {
            u32 max_in_buf = entries_bytes / entry_size;
            if (num_entries > max_in_buf) num_entries = max_in_buf;

            for (u32 i = 0; i < num_entries && out->part_count < DISKMGR_MAX_PARTS; i++) {
                const u8 *e = gpt_entries + i * entry_size;
                if (is_zero_guid(e)) continue;
                u64 first = rd_le64(e + 32);
                u64 last  = rd_le64(e + 40);
                if (last < first) continue;

                struct disk_part_info *p = &out->parts[out->part_count++];
                p->valid = 1;
                p->index = i + 1u;
                p->start_lba = first;
                p->end_lba = last;
                p->sectors = (last - first) + 1ull;
                p->size_mib = (u32)((p->sectors * (u64)out->block_size) >> 20);
                classify_gpt_guid(e, p->type_label, &p->color);
                decode_utf16le_ascii(e + 56, p->name, sizeof(p->name));
                if (!p->name[0]) {
                    strlcpy(p->name, p->type_label, sizeof(p->name));
                }
            }
        }
        return 0;
    }

    /* 2. Check Legacy MBR signature 0x55 0xAA at offset 510 */
    if (lba0_mbr && lba0_mbr[510] == 0x55u && lba0_mbr[511] == 0xAAu) {
        out->scheme = DISK_SCHEME_MBR;
        for (u32 i = 0; i < 4u && out->part_count < DISKMGR_MAX_PARTS; i++) {
            const u8 *e = lba0_mbr + 446u + i * 16u;
            u8 ptype = e[4];
            u32 start = rd_le32(e + 8);
            u32 count = rd_le32(e + 12);
            if (ptype == 0 || count == 0) continue;

            struct disk_part_info *p = &out->parts[out->part_count++];
            p->valid = 1;
            p->index = i + 1u;
            p->start_lba = start;
            p->end_lba = (u64)start + (u64)count - 1ull;
            p->sectors = count;
            p->size_mib = (u32)(((u64)count * (u64)out->block_size) >> 20);
            if (ptype == 0x0Bu || ptype == 0x0Cu) {
                strlcpy(p->type_label, "FAT32 (MBR)", sizeof(p->type_label));
                p->color = 0x0010B981u;
            } else if (ptype == 0x07u) {
                strlcpy(p->type_label, "NTFS / exFAT", sizeof(p->type_label));
                p->color = 0x003B82F6u;
            } else if (ptype == 0x83u) {
                strlcpy(p->type_label, "Linux (MBR)", sizeof(p->type_label));
                p->color = 0x0006B6D4u;
            } else if (ptype == 0xEEu) {
                strlcpy(p->type_label, "GPT Protective", sizeof(p->type_label));
                p->color = 0x00F59E0Bu;
            } else {
                strlcpy(p->type_label, "MBR Partition", sizeof(p->type_label));
                p->color = 0x0064748Bu;
            }
            strlcpy(p->name, p->type_label, sizeof(p->name));
        }
        return 0;
    }

    out->scheme = DISK_SCHEME_RAW;
    return 0;
}
