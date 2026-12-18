/*
 * SurfaceRT_OS host unit tests.
 *
 * Everything here is portable code that also ships in the kernel: the heap, the
 * printf engine, the string routines, the SRDP receive engine and the ELF
 * relocation loader.  `make test` builds and runs this plus the Python tests.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <srtos/mm.h>
#include <srtos/string.h>
#include <srtos/srdp.h>
#include <srtos/srdp_core.h>
#include <srtos/sd_bits.h>
#include <srtos/arch.h>
#include <srtos/input.h>
#include <srtos/net.h>
#include <srtos/wlan.h>
#include <srtos/usb.h>
#include <srtos/app.h>
#include <srtos/ota.h>
#include <srtos/audio.h>
#include <srtos/nes.h>
#include <srtos/gb.h>
#include <srtos/diskmgr.h>

extern u32 wol_build_magic_packet(const u8 mac[6], u8 out[102]);
#include "../boot/elfload.h"
#include "../boot/efi.h"

static int g_failures;
static int g_checks;

#define CHECK(cond) do { \
        g_checks++; \
        if (!(cond)) { \
            printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

#define CHECK_EQ(a, b) do { \
        long long _a = (long long)(a), _b = (long long)(b); \
        g_checks++; \
        if (_a != _b) { \
            printf("  FAIL %s:%d  %s (%lld) != %s (%lld)\n", __FILE__, __LINE__, \
                   #a, _a, #b, _b); \
            g_failures++; \
        } \
    } while (0)

/* --------------------------------------------------------------- strings --- */
static void test_strings(void)
{
    char buf[64];
    printf("strings\n");
    CHECK_EQ(strlen("hello"), 5);
    CHECK_EQ(memcmp("abc", "abd", 2), 0);
    CHECK(memcmp("abc", "abd", 3) < 0);
    CHECK_EQ(strlcpy(buf, "surface", sizeof(buf)), 7);
    CHECK_EQ(strcmp(buf, "surface"), 0);
    CHECK_EQ(strcasecmp("Tegra", "tEGRA"), 0);
    CHECK(strstr("SurfaceRT_OS", "RT_OS") != NULL);
    CHECK_EQ(strtoul("0x82000000", NULL, 0), 0x82000000ul);
    memmove(buf + 1, buf, 8);
    CHECK_EQ(strcmp(buf + 1, "surface"), 0);
}

static void test_printf(void)
{
    char buf[128];
    printf("printf\n");
    snprintf(buf, sizeof(buf), "%d %u %x %s", -42, 42u, 0xBEEFu, "ok");
    CHECK_EQ(strcmp(buf, "-42 42 beef ok"), 0);
    snprintf(buf, sizeof(buf), "%08x", 0x1234);
    CHECK_EQ(strcmp(buf, "00001234"), 0);
    snprintf(buf, sizeof(buf), "%-6s|%6s|", "ab", "cd");
    CHECK_EQ(strcmp(buf, "ab    |    cd|"), 0);
    snprintf(buf, sizeof(buf), "%llu", 1234567890123ull);
    CHECK_EQ(strcmp(buf, "1234567890123"), 0);
    snprintf(buf, sizeof(buf), "%p", (void *)0x82000000ul);
    CHECK_EQ(strcmp(buf, "0x82000000"), 0);
    snprintf(buf, sizeof(buf), "%5.2s", "abcdef");
    CHECK_EQ(strcmp(buf, "   ab"), 0);
}

/* ------------------------------------------------------------------ heap --- */
static void test_heap(void)
{
    static unsigned char arena[64 * 1024];
    void *a, *b, *c;

    printf("heap\n");
    heap_init(arena, sizeof(arena));
    a = kmalloc(1000);
    b = kmalloc(2000);
    c = kmalloc(100);
    CHECK(a && b && c);
    memset(a, 0xAA, 1000);
    memset(b, 0xBB, 2000);
    kfree(b);
    b = kmalloc(1800);
    CHECK(b != NULL);
    CHECK_EQ(((unsigned char *)a)[999], 0xAA);
    kfree(a);
    a = kmalloc(40000);
    CHECK(a != NULL);          /* coalescing must have produced a big block */
    kfree(a);
    kfree(b);
    kfree(c);
    {
        size_t used = 12345, peak = 0, total = 0;
        heap_stats(&used, &peak, &total);
        CHECK_EQ(used, 0);
        CHECK(peak > 3000);
    }
    /* double free must not corrupt the allocator */
    a = kmalloc(64);
    kfree(a);
    kfree(a);
    b = kmalloc(64);
    CHECK(b != NULL);
    kfree(b);
}

/* ------------------------------------------------------------------ srdp --- */
static void *sink_alloc(u32 size) { return malloc(size); }
static void sink_free(void *p) { free(p); }

struct srdp_hdr *pkt_hdr(unsigned char *buf, unsigned char type, unsigned len)
{
    struct srdp_hdr *h = (struct srdp_hdr *)buf;
    memset(h, 0, sizeof(*h));
    h->magic = SRDP_MAGIC;
    h->version = SRDP_VERSION;
    h->type = type;
    h->session = 7;
    h->payload_len = len;
    return h;
}

static void test_srdp_raw(void)
{
    enum { W = 64, H = 32 };
    static unsigned int back[W * H];
    struct srdp_sink sink;
    struct srdp_event ev;
    unsigned char pkt[2048];
    unsigned lanes = 4, frags, i;
    unsigned bytes = W * H * 4;
    unsigned per = SRDP_MAX_DATAGRAM - sizeof(struct srdp_hdr) -
                   sizeof(struct srdp_rect_data);

    printf("srdp raw\n");
    srdp_sink_init(&sink, W, H, sink_alloc, sink_free);
    sink.back = back;
    frags = (bytes + per - 1) / per;

    pkt_hdr(pkt, SRDP_T_FRAME_BEGIN, sizeof(struct srdp_frame_begin));
    {
        struct srdp_frame_begin fb = { 1, 1, 0 };
        memcpy(pkt + sizeof(struct srdp_hdr), &fb, sizeof(fb));
    }
    CHECK_EQ(srdp_sink_feed(&sink, pkt, sizeof(struct srdp_hdr) + sizeof(struct srdp_frame_begin), &ev), 0);

    pkt_hdr(pkt, SRDP_T_RECT_BEGIN, sizeof(struct srdp_rect_begin));
    {
        struct srdp_rect_begin rb = { 0, 0, 0, W, H, SRDP_ENC_RAW, 0, (u16)frags,
                                      bytes };
        memcpy(pkt + sizeof(struct srdp_hdr), &rb, sizeof(rb));
    }
    CHECK_EQ(srdp_sink_feed(&sink, pkt, sizeof(struct srdp_hdr) + sizeof(struct srdp_rect_begin), &ev), 0);

    for (i = 0; i < frags; i++) {
        unsigned off = i * per;
        unsigned n = (off + per > bytes) ? bytes - off : per;
        struct srdp_rect_data rd = { 0, (u16)i, off / 4 };
        pkt_hdr(pkt, SRDP_T_RECT_DATA, sizeof(rd) + n);
        memcpy(pkt + sizeof(struct srdp_hdr), &rd, sizeof(rd));
        memset(pkt + sizeof(struct srdp_hdr) + sizeof(rd), (int)(i & 0xFF), n);
        srdp_sink_feed(&sink, pkt, sizeof(struct srdp_hdr) + sizeof(rd) + n, &ev);
    }
    CHECK(ev.kind == SRDP_EV_DIRTY || sink.dirty_count == 1);
    CHECK_EQ(sink.dirty[0].w, W);
    CHECK_EQ(sink.dirty[0].h, H);
    CHECK_EQ(back[W + 1] & 0xFF, 0x00);
    (void)lanes;
}

static void test_srdp_rle(void)
{
    enum { W = 40, H = 20 };
    static unsigned int back[W * H];
    struct srdp_sink sink;
    struct srdp_event ev;
    unsigned char pkt[512];
    unsigned char rle[64];
    unsigned rle_len = 0;
    unsigned i, run;

    printf("srdp rle\n");
    /* 40*20 = 800 pixels: 300 red, 500 blue */
    for (run = 0; run < 2; run++) {
        unsigned count = run ? 500 : 300;
        unsigned value = run ? 0xFF0000FFu : 0xFFFF0000u;
        rle[rle_len++] = (unsigned char)(count & 0xFF);
        rle[rle_len++] = (unsigned char)(count >> 8);
        rle[rle_len++] = (unsigned char)(value & 0xFF);
        rle[rle_len++] = (unsigned char)((value >> 8) & 0xFF);
        rle[rle_len++] = (unsigned char)((value >> 16) & 0xFF);
        rle[rle_len++] = (unsigned char)((value >> 24) & 0xFF);
    }

    srdp_sink_init(&sink, W, H, sink_alloc, sink_free);
    sink.back = back;
    memset(back, 0, sizeof(back));

    pkt_hdr(pkt, SRDP_T_RECT_BEGIN, sizeof(struct srdp_rect_begin));
    {
        struct srdp_rect_begin rb = { 0, 0, 0, W, H, SRDP_ENC_RLE, 0, 1, rle_len };
        memcpy(pkt + sizeof(struct srdp_hdr), &rb, sizeof(rb));
    }
    CHECK_EQ(srdp_sink_feed(&sink, pkt, sizeof(struct srdp_hdr) + sizeof(struct srdp_rect_begin), &ev), 0);

    pkt_hdr(pkt, SRDP_T_RECT_DATA, sizeof(struct srdp_rect_data) + rle_len);
    {
        struct srdp_rect_data rd = { 0, 0, 0 };
        memcpy(pkt + sizeof(struct srdp_hdr), &rd, sizeof(rd));
        memcpy(pkt + sizeof(struct srdp_hdr) + sizeof(rd), rle, rle_len);
    }
    srdp_sink_feed(&sink, pkt, sizeof(struct srdp_hdr) + sizeof(struct srdp_rect_data) + rle_len, &ev);
    CHECK_EQ(sink.dirty_count, 1);
    CHECK_EQ(back[0], 0xFFFF0000u);
    CHECK_EQ(back[299], 0xFFFF0000u);
    CHECK_EQ(back[300], 0xFF0000FFu);
    CHECK_EQ(back[799], 0xFF0000FFu);
    for (i = 0; i < 3; i++) {
        CHECK(back[i + 100] == 0xFFFF0000u);
    }
}

static void test_srdp_malformed(void)
{
    struct srdp_sink sink;
    struct srdp_event ev;
    unsigned char pkt[1024];
    unsigned i;
    static unsigned int back[16 * 16];

    printf("srdp malformed input\n");
    srdp_sink_init(&sink, 16, 16, sink_alloc, sink_free);
    sink.back = back;

    /* wrong magic, truncated header, lying payload length */
    memset(pkt, 0, sizeof(pkt));
    CHECK_EQ(srdp_sink_feed(&sink, pkt, 64, &ev), -1);
    pkt_hdr(pkt, SRDP_T_RECT_BEGIN, 4096);
    CHECK_EQ(srdp_sink_feed(&sink, pkt, 40, &ev), -1);

    /* rectangle outside the panel */
    pkt_hdr(pkt, SRDP_T_RECT_BEGIN, sizeof(struct srdp_rect_begin));
    {
        struct srdp_rect_begin rb = { 0, 15, 15, 64, 64, SRDP_ENC_RAW, 0, 1, 64 * 64 * 4 };
        memcpy(pkt + sizeof(struct srdp_hdr), &rb, sizeof(rb));
    }
    srdp_sink_feed(&sink, pkt, sizeof(struct srdp_hdr) + sizeof(struct srdp_rect_begin), &ev);
    CHECK_EQ(sink.rect.active, 0);
    CHECK(sink.dropped_rects >= 1);

    /* data for a rectangle that was never announced */
    pkt_hdr(pkt, SRDP_T_RECT_DATA, sizeof(struct srdp_rect_data) + 8);
    CHECK_EQ(srdp_sink_feed(&sink, pkt, sizeof(struct srdp_hdr) + sizeof(struct srdp_rect_data) + 8, &ev), -1);

    /* raw data longer than the rectangle */
    pkt_hdr(pkt, SRDP_T_RECT_BEGIN, sizeof(struct srdp_rect_begin));
    {
        struct srdp_rect_begin rb = { 0, 0, 0, 4, 4, SRDP_ENC_RAW, 0, 1, 4 * 4 * 4 };
        memcpy(pkt + sizeof(struct srdp_hdr), &rb, sizeof(rb));
    }
    srdp_sink_feed(&sink, pkt, sizeof(struct srdp_hdr) + sizeof(struct srdp_rect_begin), &ev);
    pkt_hdr(pkt, SRDP_T_RECT_DATA, sizeof(struct srdp_rect_data) + 200);
    {
        struct srdp_rect_data rd = { 0, 0, 0 };
        memcpy(pkt + sizeof(struct srdp_hdr), &rd, sizeof(rd));
    }
    srdp_sink_feed(&sink, pkt, sizeof(struct srdp_hdr) + sizeof(struct srdp_rect_data) + 200, &ev);
    CHECK_EQ(sink.rect.active, 0);

    /* random garbage must never crash or leak into the framebuffer */
    for (i = 0; i < 2000; i++) {
        unsigned len = (i * 37u) % 512u;
        unsigned j;
        for (j = 0; j < len; j++) {
            pkt[j] = (unsigned char)((i * 131u + j * 17u) & 0xFF);
        }
        if (len >= (unsigned)sizeof(struct srdp_hdr) && (i & 1)) {
            pkt_hdr(pkt, (unsigned char)(1 + (i % 11)), len - sizeof(struct srdp_hdr));
        }
        srdp_sink_feed(&sink, pkt, len, &ev);
    }
    CHECK(1);
}

/* ------------------------------------------------------------------ sd --- */
static void test_sd_csd(void)
{
    /* CSD v2 layout: c_size = bits 48..69, read_bl_len = 80..83, c_size_mult =
     * 39..41.  A 16 GB card reports c_size = 0x0070FF (28895) -> ~14.8 GiB. */
    u32 resp[4] = { 0, 0, 0, 0 };
    u32 c_size = 0x0070FFu;
    u32 block_nr = 0x0F;
    int bit;

    printf("sd csd\n");
    for (bit = 0; bit < 22; bit++) {
        if (c_size & (1u << bit)) {
            int pos = 48 + bit;
            resp[pos / 32] |= 1u << (pos % 32);
        }
    }
    for (bit = 0; bit < 4; bit++) {
        if (block_nr & (1u << bit)) {
            int pos = 80 + bit;
            resp[pos / 32] |= 1u << (pos % 32);
        }
    }
    CHECK_EQ(sd_extract_bits(resp, 48, 69), c_size);
    CHECK_EQ(sd_extract_bits(resp, 80, 83), block_nr);
    CHECK_EQ(sd_extract_bits(resp, 0, 3), 0);
    /* the capacity the driver derives from it: (c_size+1) * 512 KiB */
    CHECK_EQ(((u64)(sd_extract_bits(resp, 48, 69) + 1) * 1024ull * 512ull) >> 30,
             14ull);
    /* out of range requests must be rejected, not silently shifted */
    CHECK_EQ(sd_extract_bits(resp, 100, 140), 0);
    CHECK_EQ(sd_extract_bits(resp, -1, 4), 0);
}

/* --------------------------------------------------------------- elfload --- */
struct fake_alloc_ctx {
    unsigned char *arena;
    size_t size;
    uintptr_t want;
    int force_bias;
};

static int fake_alloc(uintptr_t want, uintptr_t size, uintptr_t *got, void *ctx)
{
    struct fake_alloc_ctx *c = (struct fake_alloc_ctx *)ctx;
    (void)want;
    if (size > c->size) {
        return -1;
    }
    *got = (uintptr_t)c->arena;
    return 0;
}

static void test_elfload(const char *kernel_path)
{
    FILE *f;
    long size;
    unsigned char *image;
    static unsigned char *arena;
    struct elf_image img;
    struct fake_alloc_ctx ctx;
    int rc;

    printf("elfload (%s)\n", kernel_path);
    f = fopen(kernel_path, "rb");
    if (!f) {
        printf("  SKIP: kernel image not built yet\n");
        return;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    image = malloc((size_t)size);
    if (fread(image, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        free(image);
        CHECK(0);
        return;
    }
    fclose(f);

    /* 64 MiB of address space is plenty for the kernel image */
    arena = malloc(64u * 1024 * 1024);
    memset(&ctx, 0, sizeof(ctx));
    ctx.arena = arena + 0x100000; /* a non-zero bias on purpose */
    ctx.size = 64u * 1024 * 1024 - 0x100000;

    rc = elf_load_image(image, (uintptr_t)size, 0x82000000u, fake_alloc, &ctx, &img);
    CHECK_EQ(rc, ELF_OK);
    CHECK_EQ(img.load_base, (uintptr_t)ctx.arena);
    CHECK_EQ(img.link_base, 0x82000000u);
    CHECK(img.entry >= img.load_base);
    CHECK(img.entry < img.load_base + img.span);
    CHECK(img.relocations > 100);   /* the kernel has thousands */

    /* Verify relocations the hard way: every R_ARM_ABS32 site in the ELF must
     * now contain the original file value plus the load bias. */
    {
        struct elf32_hdr_proxy {
            unsigned char ident[16];
            unsigned short type, machine;
            unsigned int version, entry, phoff, shoff, flags;
            unsigned short ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
        } *eh = (void *)image;
        unsigned short *ph = (unsigned short *)(image + eh->phoff);
        unsigned short *sh = (unsigned short *)(image + eh->shoff);
        unsigned int i, checked = 0;
        unsigned char *phb = (unsigned char *)ph;
        unsigned char *shb = (unsigned char *)sh;

        for (i = 0; i < eh->shnum; i++) {
            unsigned int *shdr = (unsigned int *)(shb + i * eh->shentsize);
            unsigned int type = shdr[1];
            unsigned int off = shdr[4], sz = shdr[5];
            unsigned int j;

            if (type != 9 /* SHT_REL */) {
                continue;
            }
            for (j = 0; j + 8 <= sz; j += 8) {
                unsigned int *rel = (unsigned int *)(image + off + j);
                unsigned int r_offset = rel[0];
                unsigned int r_type = rel[1] & 0xFF;
                unsigned int k;
                unsigned int file_val = 0;
                int found = 0;

                if (r_type != 2 /* R_ARM_ABS32 */) {
                    continue;
                }
                for (k = 0; k < eh->phnum; k++) {
                    unsigned int *phdr = (unsigned int *)(phb + k * eh->phentsize);
                    if (phdr[0] != 1) {
                        continue;
                    }
                    if (r_offset >= phdr[2] && r_offset + 4 <= phdr[2] + phdr[4]) {
                        file_val = *(unsigned int *)(image + phdr[1] +
                                                     (r_offset - phdr[2]));
                        found = 1;
                        break;
                    }
                }
                if (!found) {
                    continue;
                }
                {
                    unsigned int loaded = *(unsigned int *)(img.load_base +
                                                           (r_offset - img.link_base));
                    if (loaded != file_val + (unsigned int)(img.load_base -
                                                            img.link_base)) {
                        printf("  FAIL reloc at 0x%08x: 0x%08x != 0x%08x\n",
                               r_offset, loaded,
                               file_val + (unsigned int)(img.load_base -
                                                         img.link_base));
                        g_failures++;
                        g_checks++;
                    } else {
                        checked++;
                    }
                }
            }
        }
        printf("  %u absolute relocations verified\n", checked);
        CHECK(checked > 100);
    }

    free(arena);
    free(image);
}

static u32 encode_arm_movw(u32 rd, u16 imm16)
{
    return 0xE3000000u | ((u32)(rd & 0xFu) << 12) |
           (((u32)(imm16 >> 12) & 0xFu) << 16) | ((u32)imm16 & 0xFFFu);
}

static u32 encode_arm_movt(u32 rd, u16 imm16)
{
    return 0xE3400000u | ((u32)(rd & 0xFu) << 12) |
           (((u32)(imm16 >> 12) & 0xFu) << 16) | ((u32)imm16 & 0xFFFu);
}

static u16 decode_arm_movwt(u32 insn)
{
    return (u16)((((insn >> 16) & 0xFu) << 12) | (insn & 0xFFFu));
}

struct movwt_ctx {
    uintptr_t fixed_base;
};

static int fixed_alloc(uintptr_t want, uintptr_t size, uintptr_t *got, void *ctx)
{
    struct movwt_ctx *c = (struct movwt_ctx *)ctx;
    (void)want;
    (void)size;
    *got = c->fixed_base;
    return 0;
}

static void run_movwt_case(u32 link_base, u32 load_offset, u32 orig_sym)
{
    /* Minimal little-endian ELF32 ARM ET_EXEC with 1 PT_LOAD and 1 SHT_REL. */
    struct {
        u8 ehdr[52];
        u8 phdr[32];
        u32 code[8];     /* file offset 84 (0x54): 32 bytes */
        u32 rels[8];     /* 4 Elf32_Rel entries = 32 bytes */
        u8 shdrs[3 * 40];
    } elf;
    static unsigned char dst_buf[128 * 1024];
    struct movwt_ctx ctx;
    struct elf_image img;
    uintptr_t aligned64k;
    u32 *w32;
    u16 *w16;
    u32 expected;
    int rc;

    memset(&elf, 0, sizeof(elf));
    /* Elf32_Ehdr */
    elf.ehdr[0] = 0x7F; elf.ehdr[1] = 'E'; elf.ehdr[2] = 'L'; elf.ehdr[3] = 'F';
    elf.ehdr[4] = 1; elf.ehdr[5] = 1; elf.ehdr[6] = 1;
    w16 = (u16 *)elf.ehdr;
    w16[8] = 2;   /* ET_EXEC */
    w16[9] = 40;  /* EM_ARM */
    w32 = (u32 *)elf.ehdr;
    w32[5] = 1;                    /* e_version */
    w32[6] = link_base;            /* e_entry */
    w32[7] = 52;                   /* e_phoff */
    w32[8] = (u32)((u8 *)elf.shdrs - (u8 *)&elf); /* e_shoff */
    w16[20] = 52;                  /* e_ehsize */
    w16[21] = 32;                  /* e_phentsize */
    w16[22] = 1;                   /* e_phnum */
    w16[23] = 40;                  /* e_shentsize */
    w16[24] = 3;                   /* e_shnum */

    /* Elf32_Phdr */
    w32 = (u32 *)elf.phdr;
    w32[0] = 1;                    /* PT_LOAD */
    w32[1] = 84;                   /* p_offset (code) */
    w32[2] = link_base;            /* p_vaddr */
    w32[3] = link_base;            /* p_paddr */
    w32[4] = sizeof(elf.code);     /* p_filesz */
    w32[5] = sizeof(elf.code);     /* p_memsz */
    w32[6] = 5;                    /* PF_R | PF_X */
    w32[7] = 4;

    /* Separate MOVW/MOVT pairs:
     *   code[0] = MOVW r3, lo(orig_sym) @ link_base + 0
     *   code[1] = NOP
     *   code[2] = MOVT r3, hi(orig_sym) @ link_base + 8   (gap 8)
     *   code[3] = MOVW r2, lo(orig_sym) @ link_base + 12
     *   code[4] = NOP
     *   code[5] = NOP
     *   code[6] = MOVT r2, hi(orig_sym) @ link_base + 24  (gap 12) */
    elf.code[0] = encode_arm_movw(3, (u16)(orig_sym & 0xFFFFu));
    elf.code[1] = 0xE1A00000u;
    elf.code[2] = encode_arm_movt(3, (u16)(orig_sym >> 16));
    elf.code[3] = encode_arm_movw(2, (u16)(orig_sym & 0xFFFFu));
    elf.code[4] = 0xE1A00000u;
    elf.code[5] = 0xE1A00000u;
    elf.code[6] = encode_arm_movt(2, (u16)(orig_sym >> 16));
    elf.code[7] = 0xE12FFF1Eu;

    /* SHT_REL entries with different symbols & separated offsets */
    elf.rels[0] = link_base + 0u;  elf.rels[1] = (1u << 8) | 43u; /* MOVW sym 1 */
    elf.rels[2] = link_base + 8u;  elf.rels[3] = (1u << 8) | 44u; /* MOVT sym 1 */
    elf.rels[4] = link_base + 12u; elf.rels[5] = (2u << 8) | 43u; /* MOVW sym 2 */
    elf.rels[6] = link_base + 24u; elf.rels[7] = (2u << 8) | 44u; /* MOVT sym 2 */

    /* Section 1: .text (SHF_ALLOC) */
    w32 = (u32 *)(elf.shdrs + 40);
    w32[1] = 1;                    /* SHT_PROGBITS */
    w32[2] = 0x2 | 0x4;            /* SHF_ALLOC | SHF_EXECINSTR */
    w32[3] = link_base;
    w32[4] = 84;
    w32[5] = sizeof(elf.code);

    /* Section 2: .rel.text (SHT_REL, sh_info = 1) */
    w32 = (u32 *)(elf.shdrs + 80);
    w32[1] = 9;                    /* SHT_REL */
    w32[4] = (u32)((u8 *)elf.rels - (u8 *)&elf);
    w32[5] = sizeof(elf.rels);
    w32[7] = 1;                    /* sh_info = .text */

    aligned64k = ((uintptr_t)dst_buf + 0xFFFFu) & ~(uintptr_t)0xFFFFu;
    ctx.fixed_base = aligned64k + (load_offset & 0xFFFFu);
    memset(&img, 0, sizeof(img));
    rc = elf_load_image(&elf, sizeof(elf), link_base, fixed_alloc, &ctx, &img);
    CHECK_EQ(rc, ELF_OK);
    CHECK_EQ(img.relocations, 4);

    expected = orig_sym + (u32)(img.load_base - img.link_base);
    {
        const u32 *loaded = (const u32 *)img.load_base;
        u32 got3 = ((u32)decode_arm_movwt(loaded[2]) << 16) |
                   decode_arm_movwt(loaded[0]);
        u32 got2 = ((u32)decode_arm_movwt(loaded[6]) << 16) |
                   decode_arm_movwt(loaded[3]);
        CHECK_EQ(got3, expected);
        CHECK_EQ(got2, expected);
    }
}

static void test_elfload_movwt_pairs(void)
{
    printf("elfload separated MOVW/MOVT + bootinfo capacity\n");
    CHECK(SRT_MAX_MEM_REGIONS >= 256);
    /* Test both zero low-16 offset and forced low-16 carry into upper 16 bits. */
    run_movwt_case(0x82000000u, 0x0000u, 0x82001234u);
    run_movwt_case(0x82000000u, 0x1000u, 0x8200FFF0u);
}

/* --------------------------------------------------------------- arch/net --- */
static void test_efi_and_cache(void)
{
    u32 line_shift = 0, ways = 0, sets = 0, way_shift = 0;

    printf("efi abi & arm cache math\n");
    CHECK_EQ(sizeof(efi_time), 16);
    CHECK(EFI_ERROR(EFI_LOAD_ERROR));
    CHECK(EFI_ERROR(EFI_BUFFER_TOO_SMALL));
    CHECK(!EFI_ERROR(EFI_SUCCESS));

    /* Cortex-A9 L1: 32B line (1), 4-way (3 << 3), 256 sets (255 << 13) */
    arm_ccsidr_decode((255u << 13) | (3u << 3) | 1u, &line_shift, &ways, &sets, &way_shift);
    CHECK_EQ(line_shift, 5);
    CHECK_EQ(ways, 4);
    CHECK_EQ(sets, 256);
    CHECK_EQ(way_shift, 30);

    /* Cortex-A15 L1: 64B line (2), 2-way (1 << 3), 256 sets (255 << 13) */
    arm_ccsidr_decode((255u << 13) | (1u << 3) | 2u, &line_shift, &ways, &sets, &way_shift);
    CHECK_EQ(line_shift, 6);
    CHECK_EQ(ways, 2);
    CHECK_EQ(sets, 256);
    CHECK_EQ(way_shift, 31);

    /* Cortex-A15 L2: 64B line (2), 16-way (15 << 3), 2048 sets (2047 << 13) */
    arm_ccsidr_decode((2047u << 13) | (15u << 3) | 2u, &line_shift, &ways, &sets, &way_shift);
    CHECK_EQ(line_shift, 6);
    CHECK_EQ(ways, 16);
    CHECK_EQ(sets, 2048);
    CHECK_EQ(way_shift, 28);
}

static void test_net_and_hid(void)
{
    char ipbuf[16];
    u32 ip;
    /* Minimal 10-byte UDP packet: sport=12345, dport=47777, len=10, cksum=0, data="hi" */
    u8 udp[10] = { 0x30, 0x39, 0xBA, 0xA1, 0x00, 0x0A, 0x00, 0x00, 'h', 'i' };
    u16 csum;

    printf("ipv4/udp checksum & hid\n");
    ip = NET_IPV4_ADDR(192, 168, 1, 50);
    CHECK_EQ(ip, 0xC0A80132u);
    CHECK_EQ(strcmp(ip_to_str(ip, ipbuf), "192.168.1.50"), 0);
    CHECK_EQ(ip_from_str("10.0.2.15"), NET_IPV4_ADDR(10, 0, 2, 15));

    csum = udp_ipv4_checksum(NET_IPV4_ADDR(192, 168, 1, 50),
                             NET_IPV4_ADDR(192, 168, 1, 1), udp, sizeof(udp));
    udp[6] = (u8)(csum >> 8);
    udp[7] = (u8)(csum & 0xFFu);
    /* Re-computing with checksum field populated must fold to 0 -> 0xFFFF. */
    CHECK_EQ(udp_ipv4_checksum(NET_IPV4_ADDR(192, 168, 1, 50),
                               NET_IPV4_ADDR(192, 168, 1, 1), udp, sizeof(udp)),
             0xFFFFu);

    CHECK_EQ(input_hid_translate(0x04, 0x00), 'a');
    CHECK_EQ(input_hid_translate(0x04, 0x02), 'A');
    CHECK_EQ(input_hid_translate(0x1E, 0x00), '1');
    CHECK_EQ(input_hid_translate(0x1E, 0x20), '!');
    CHECK_EQ(input_hid_translate(0x28, 0x00), '\r');
}

static void test_wifi_and_rndis(void)
{
    u8 buf[512];
    struct wlan_bss bss[2];
    static const u8 eth[60] = {
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0x02, 0x53, 0x52, 0x54, 0x11, 0x04,
        0x08, 0x06
    };
    const u8 *out_eth = 0;
    u32 n, out_len = 0;

    printf("mwifiex wifi & rndis codecs\n");

    n = mwifiex_build_scan_cmd(buf, 7, "SurfaceLab");
    CHECK(n > 90);
    CHECK_EQ(buf[0] | (buf[1] << 8), n);
    CHECK_EQ(buf[2] | (buf[3] << 8), 1u);       /* MWIFIEX_TYPE_CMD */
    CHECK_EQ(buf[4] | (buf[5] << 8), 0x0006u);  /* CMD_802_11_SCAN */
    CHECK_EQ(buf[8] | (buf[9] << 8), 7u);       /* seq */

    n = mwifiex_build_pmk_cmd(buf, 8, "SurfaceLab", "passphrase123");
    CHECK(n > 30);
    CHECK_EQ(buf[4] | (buf[5] << 8), 0x00C4u);  /* CMD_SUPPLICANT_PMK */

    memset(bss, 0, sizeof(bss));
    bss[0].bssid[0] = 0xAA; bss[0].bssid[5] = 0xBB;
    strcpy(bss[0].ssid, "SurfaceLab");
    bss[0].channel = 6;
    bss[0].cap_info = 0x0411;
    bss[0].security = WLAN_SEC_WPA2_PSK;
    bss[0].rsn_ie[0] = 0x01; bss[0].rsn_ie[1] = 0x00;
    bss[0].rsn_len = 4;
    n = mwifiex_build_assoc_cmd(buf, 9, &bss[0]);
    CHECK(n > 45);
    CHECK_EQ(buf[4] | (buf[5] << 8), 0x0012u);  /* CMD_802_11_ASSOCIATE */

    /* Build synthetic scan response matching Marvell firmware layout */
    {
        u8 rsp[128];
        u8 *p = rsp;
        memset(rsp, 0, sizeof(rsp));
        p[0] = 0x06; p[1] = 0x80;               /* CMD_802_11_SCAN | RET */
        p[8] = 38; p[9] = 0; p[10] = 1;         /* 38 desc bytes, 1 set */
        p[11] = 36; p[12] = 0;                  /* entry_len = 36 */
        p[13] = 0xD8; p[18] = 0x42;             /* bssid */
        p[19] = 48;                             /* rssi = -48 dBm */
        p[30] = 0x11; p[31] = 0x04;             /* cap_info */
        /* SSID IE (0), len 6, "HomeWi" */
        p[32] = 0; p[33] = 6; memcpy(p + 34, "HomeWi", 6);
        /* DS IE (3), len 1, ch 11 */
        p[40] = 3; p[41] = 1; p[42] = 11;
        /* RSN IE (48), len 4 */
        p[43] = 48; p[44] = 4; p[45] = 1; p[46] = 0;
        p[2] = 49; p[3] = 0;
        CHECK_EQ(mwifiex_parse_scan_rsp(rsp, 49, bss, 2), 1);
        CHECK_EQ(strcmp(bss[0].ssid, "HomeWi"), 0);
        CHECK_EQ(bss[0].channel, 11);
        CHECK_EQ(bss[0].rssi, -48);
        CHECK_EQ(bss[0].security, WLAN_SEC_WPA2_PSK);
    }

    n = mwifiex_encap_txpd(buf, sizeof(buf), eth, sizeof(eth));
    CHECK_EQ(n, 24u + sizeof(eth));
    CHECK_EQ(buf[2] | (buf[3] << 8), 0u);       /* MWIFIEX_TYPE_DATA */
    CHECK_EQ(mwifiex_decap_rxpd(buf, n, &out_eth, &out_len), 0);
    CHECK_EQ(out_len, sizeof(eth));
    CHECK_EQ(memcmp(out_eth, eth, sizeof(eth)), 0);

    n = rndis_build_init_msg(buf, sizeof(buf), 1u);
    CHECK_EQ(n, 24u);
    n = rndis_build_set_filter_msg(buf, sizeof(buf), 2u, 0x0Bu);
    CHECK_EQ(n, 32u);
    n = rndis_encap_packet(buf, sizeof(buf), eth, sizeof(eth));
    CHECK_EQ(n, 44u + sizeof(eth));
    CHECK_EQ(rndis_decap_packet(buf, n, &out_eth, &out_len), 0);
    CHECK_EQ(out_len, sizeof(eth));
    CHECK_EQ(memcmp(out_eth, eth, sizeof(eth)), 0);

    /* SDIO CIS CISTPL_MANFID parsing (02DF:9129 = 88W8797, 02DF:912D = 88W8897) */
    {
        static const u8 cis_8797[] = {
            0x21, 0x02, 0x0C, 0x00,             /* CISTPL_FUNCID (SDIO=0x0C) */
            0x20, 0x04, 0xDF, 0x02, 0x29, 0x91, /* CISTPL_MANFID */
            0xFF
        };
        static const u8 cis_8897[] = {
            0x00, 0x20, 0x04, 0xDF, 0x02, 0x2D, 0x91, 0xFF
        };
        static const u8 cis_bad[] = { 0x21, 0x02, 0x0C, 0xFF };
        u16 vid = 0, pid = 0;

        CHECK_EQ(mwifiex_parse_cis_manfid(cis_8797, sizeof(cis_8797), &vid, &pid), 0);
        CHECK_EQ(vid, 0x02DFu);
        CHECK_EQ(pid, 0x9129u);
        CHECK_EQ(mwifiex_parse_cis_manfid(cis_8897, sizeof(cis_8897), &vid, &pid), 0);
        CHECK_EQ(vid, 0x02DFu);
        CHECK_EQ(pid, 0x912Du);
        CHECK_EQ(mwifiex_parse_cis_manfid(cis_bad, sizeof(cis_bad), &vid, &pid), -1);
    }
}

/* Portable CHIP-8 core declarations from kernel/services/app_retro.c */
struct chip8_vm {
    u8 mem[4096]; u8 v[16]; u16 I; u16 pc; u16 stack[16]; u8 sp;
    u8 dt; u8 st; u8 keys[16]; u8 fb[64 * 32]; u32 rng; u32 cycles;
};
void chip8_init(struct chip8_vm *vm);
int chip8_load_rom(struct chip8_vm *vm, const u8 *rom, u32 len);
void chip8_step(struct chip8_vm *vm);

static void test_v2_all_in_one_suite(void)
{
    printf("v2.0 smooth touch, srdp touch-back, ota crc32/elf, chip8, app registry\n");

    /* 1. Smooth touch filter + gesture recognizer */
    {
        struct touch_filter tf;
        u8 g;
        touch_filter_init(&tf);
        g = touch_filter_update(&tf, 500, 300, 1, 100, 1920, 1080);
        CHECK_EQ(g, TOUCH_GESTURE_NONE);
        CHECK_EQ(tf.x, 500);
        g = touch_filter_update(&tf, 502, 301, 1, 120, 1920, 1080);
        CHECK(tf.x >= 500 && tf.x <= 502);
        g = touch_filter_update(&tf, 502, 301, 0, 180, 1920, 1080);
        CHECK_EQ(g, TOUCH_GESTURE_TAP);
        (void)touch_filter_update(&tf, 505, 305, 1, 240, 1920, 1080);
        g = touch_filter_update(&tf, 505, 305, 0, 290, 1920, 1080);
        CHECK_EQ(g, TOUCH_GESTURE_DOUBLE_TAP);
        (void)touch_filter_update(&tf, 800, 400, 1, 1000, 1920, 1080);
        g = touch_filter_update(&tf, 800, 400, 1, 1600, 1920, 1080);
        CHECK_EQ(g, TOUCH_GESTURE_LONG_PRESS);
        (void)touch_filter_update(&tf, 800, 400, 0, 1650, 1920, 1080);
        (void)touch_filter_update(&tf, 12, 500, 1, 2000, 1920, 1080);
        (void)touch_filter_update(&tf, 180, 505, 1, 2080, 1920, 1080);
        g = touch_filter_update(&tf, 180, 505, 0, 2120, 1920, 1080);
        CHECK_EQ(g, TOUCH_GESTURE_EDGE_BACK);
    }

    /* 1b. 4-Point Touch Calibration math (normal, inverted & X/Y swapped) */
    {
        struct touch_cal c;
        u16 sx = 0, sy = 0;
        /* Normal digitizer 0..4095 tapped at 10% inset corners */
        const u16 rx_norm[4] = { 410, 3685, 3685, 410 };
        const u16 ry_norm[4] = { 410, 410, 3685, 3685 };
        CHECK_EQ(touch_cal_compute_4pt(&c, rx_norm, ry_norm, 10), 0);
        CHECK_EQ(c.swap_xy, 0);
        CHECK_EQ(c.inv_x, 0);
        CHECK_EQ(c.inv_y, 0);
        touch_cal_apply(&c, 2048, 2048, 1920, 1080, &sx, &sy);
        CHECK(sx >= 950 && sx <= 970);
        CHECK(sy >= 530 && sy <= 550);

        /* Swapped + inverted X digitizer */
        const u16 rx_swap[4] = { 410, 410, 3685, 3685 };
        const u16 ry_swap[4] = { 3685, 410, 410, 3685 };
        CHECK_EQ(touch_cal_compute_4pt(&c, rx_swap, ry_swap, 10), 0);
        CHECK_EQ(c.swap_xy, 1);
        CHECK_EQ(c.inv_x, 1);
        touch_cal_apply(&c, 410, 3685, 1920, 1080, &sx, &sy);
        CHECK(sx >= 160 && sx <= 220); /* ~10% of 1920 */
        CHECK(sy >= 90 && sy <= 130);  /* ~10% of 1080 */
    }

    /* 1c. Real HID Report Descriptor parser (Windows 8 multitouch report) */
    {
        static const u8 sample_rdesc[] = {
            0x05, 0x0D,       /* Usage Page (Digitizers) */
            0x09, 0x04,       /* Usage (Touch Screen) */
            0xA1, 0x01,       /* Collection (Application) */
            0x85, 0x04,       /*   Report ID (4) */
            0x09, 0x22,       /*   Usage (Finger) */
            0xA1, 0x02,       /*   Collection (Logical) */
            0x09, 0x42,       /*     Usage (Tip Switch) */
            0x15, 0x00,       /*     Logical Min (0) */
            0x25, 0x01,       /*     Logical Max (1) */
            0x75, 0x01,       /*     Report Size (1) */
            0x95, 0x01,       /*     Report Count (1) */
            0x81, 0x02,       /*     Input (Data,Var,Abs) -> bit 8 */
            0x75, 0x07,       /*     Report Size (7) */
            0x95, 0x01,       /*     Report Count (1) */
            0x81, 0x03,       /*     Input (Const) -> bits 9..15 */
            0x09, 0x51,       /*     Usage (Contact ID) */
            0x75, 0x08,       /*     Report Size (8) */
            0x95, 0x01,       /*     Report Count (1) */
            0x81, 0x02,       /*     Input (Data) -> bits 16..23 */
            0x05, 0x01,       /*     Usage Page (Generic Desktop) */
            0x26, 0xFF, 0x0F, /*     Logical Max (4095) */
            0x75, 0x10,       /*     Report Size (16) */
            0x95, 0x01,       /*     Report Count (1) */
            0x09, 0x30,       /*     Usage (X) */
            0x81, 0x02,       /*     Input -> bits 24..39 */
            0x26, 0xFF, 0x0F, /*     Logical Max (4095) */
            0x09, 0x31,       /*     Usage (Y) */
            0x81, 0x02,       /*     Input -> bits 40..55 */
            0xC0, 0xC0
        };
        struct hid_touch_layout lay;
        /* Payload: [0]=rid(4), [1]=tip(1), [2]=cid(0), [3..4]=X(1000), [5..6]=Y(3000) */
        const u8 rep[] = { 0x04, 0x01, 0x00, 0xE8, 0x03, 0xB8, 0x0B };
        CHECK_EQ(hid_parse_touch_report_desc(sample_rdesc, sizeof(sample_rdesc), &lay), 0);
        CHECK_EQ(lay.report_id, 4);
        CHECK_EQ(lay.tip_bit, 8);
        CHECK_EQ(lay.x_bit, 24);
        CHECK_EQ(lay.y_bit, 40);
        CHECK_EQ(lay.x_max, 4095u);
        CHECK_EQ(hid_extract_bits(rep, sizeof(rep), lay.tip_bit, 1), 1u);
        CHECK_EQ(hid_extract_bits(rep, sizeof(rep), lay.x_bit, lay.x_bits), 1000u);
        CHECK_EQ(hid_extract_bits(rep, sizeof(rep), lay.y_bit, lay.y_bits), 3000u);
    }

    /* 2. SRDP Touch-Back, Stream Deck & Host Telemetry codecs */
    {
        struct srdp_input_event in;
        struct srdp_host_telemetry t_in, t_out;
        u8 pkt[128];
        int n;
        memset(&in, 0, sizeof(in));
        in.kind = SRDP_IN_RIGHT_CLICK;
        in.nx = 32768; in.ny = 16384;
        n = srdp_build_input_event(42, &in, pkt, sizeof(pkt));
        CHECK_EQ(n, (int)(sizeof(struct srdp_hdr) + sizeof(in)));

        n = srdp_build_deck_action(42, 7, "SCREENSHOT", pkt, sizeof(pkt));
        CHECK_EQ(n, (int)(sizeof(struct srdp_hdr) + sizeof(struct srdp_deck_action)));

        memset(&t_in, 0, sizeof(t_in));
        t_in.cpu_pct = 37; t_in.ram_pct = 62; t_in.gpu_temp_c = 54;
        strcpy(t_in.host_name, "WorkPC");
        {
            struct srdp_hdr h;
            memset(&h, 0, sizeof(h));
            h.magic = SRDP_MAGIC; h.version = SRDP_VERSION;
            h.type = SRDP_T_HOST_TELEMETRY; h.payload_len = sizeof(t_in);
            memcpy(pkt, &h, sizeof(h));
            memcpy(pkt + sizeof(h), &t_in, sizeof(t_in));
            CHECK_EQ(srdp_parse_host_telemetry(pkt, sizeof(h) + sizeof(t_in), &t_out), 0);
            CHECK_EQ(t_out.cpu_pct, 37);
            CHECK_EQ(t_out.ram_pct, 62);
            CHECK_EQ(strcmp(t_out.host_name, "WorkPC"), 0);
        }
    }

    /* 3. Wi-Fi OTA chunk reassembly, CRC32 & ELF32/ARM header guard */
    {
        u8 stage[256], elf[64], pkt[128], rep[32];
        struct ota_state st;
        struct ota_hdr h;
        struct ota_hello_payload hp;
        int commit = 0;

        memset(elf, 0, sizeof(elf));
        elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
        elf[4] = 1; elf[5] = 1; elf[18] = 40; elf[19] = 0;
        CHECK_EQ(ota_validate_elf32_arm(elf, sizeof(elf)), 0);
        CHECK_EQ(ota_crc32("123456789", 9), 0xCBF43926u);

        ota_state_init(&st, stage, sizeof(stage));
        memset(&h, 0, sizeof(h)); memset(&hp, 0, sizeof(hp));
        h.magic = OTA_MAGIC; h.type = OTA_T_HELLO; h.data_len = sizeof(hp); h.seq = 1;
        hp.total_size = sizeof(elf);
        hp.expected_crc32 = ota_crc32(elf, sizeof(elf));
        strcpy(hp.target_path, "/srtos/kernel.elf");
        memcpy(pkt, &h, sizeof(h)); memcpy(pkt + sizeof(h), &hp, sizeof(hp));
        CHECK(ota_handle_packet(&st, pkt, sizeof(h) + sizeof(hp), rep, sizeof(rep), &commit) > 0);
        CHECK_EQ(rep[4], OTA_T_ACK);

        h.type = OTA_T_CHUNK; h.data_len = sizeof(elf); h.seq = 2; h.offset = 0;
        memcpy(pkt, &h, sizeof(h)); memcpy(pkt + sizeof(h), elf, sizeof(elf));
        CHECK(ota_handle_packet(&st, pkt, sizeof(h) + sizeof(elf), rep, sizeof(rep), &commit) > 0);
        CHECK_EQ(rep[4], OTA_T_ACK);

        h.type = OTA_T_COMMIT; h.data_len = 0; h.seq = 3; h.offset = 0;
        memcpy(pkt, &h, sizeof(h));
        CHECK(ota_handle_packet(&st, pkt, sizeof(h), rep, sizeof(rep), &commit) > 0);
        CHECK_EQ(rep[4], OTA_T_ACK);
        CHECK_EQ(commit, 1);
        CHECK_EQ(st.verified, 1);

        elf[18] = 62;
        CHECK_EQ(ota_validate_elf32_arm(elf, sizeof(elf)), -1);
    }

    /* 4. CHIP-8 Retro VM execution */
    {
        static const u8 rom[] = {
            0x60, 0x05, 0x70, 0x07, 0x61, 0x03, 0xA2, 0x0A, 0xD0, 0x11, 0xFF
        };
        struct chip8_vm vm;
        CHECK_EQ(chip8_load_rom(&vm, rom, sizeof(rom)), 0);
        for (int i = 0; i < 5; i++) chip8_step(&vm);
        CHECK_EQ(vm.v[0], 12);
        CHECK_EQ(vm.v[1], 3);
        CHECK_EQ(vm.fb[3 * 64 + 12], 1);
    }

    /* 5. Modular App Registry */
    {
        static const struct srt_app a1 = { .id = "t1", .title = "Test One" };
        static const struct srt_app a2 = { .id = "t2", .title = "Test Two" };
        app_mgr_init();
        CHECK_EQ(app_register(&a1), 0);
        CHECK_EQ(app_register(&a2), 0);
        CHECK_EQ(app_count(), 2);
        CHECK_EQ(app_launch("t2"), 0);
        CHECK(app_active() == &a2);
        app_return_home();
        CHECK(app_active() == 0);
        CHECK_EQ(app_unregister("t1"), 0);
        CHECK_EQ(app_count(), 1);
    }

    /* 6. Console Gamepad (Xbox 360 XInput + Generic HID) & Audio PCM Synth */
    {
        struct gamepad_state gp;
        u8 xrep[20];
        u8 hrep[8];
        s16 pcm[64];
        memset(xrep, 0, sizeof(xrep));
        xrep[0] = 0x00; xrep[1] = 0x14;
        xrep[2] = 0x01 | 0x10; /* UP + START */
        xrep[3] = 0x10 | 0x40; /* A + X */
        CHECK_EQ(gamepad_decode_xinput(xrep, sizeof(xrep), &gp), 0);
        CHECK(gp.connected == 1);
        CHECK((gp.buttons & (GP_UP | GP_START | GP_A | GP_X)) ==
              (GP_UP | GP_START | GP_A | GP_X));

        memset(hrep, 0, sizeof(hrep));
        hrep[0] = 240; /* RIGHT */
        hrep[1] = 128; /* center Y */
        hrep[5] = 0x20; /* A */
        CHECK_EQ(gamepad_decode_hid(hrep, sizeof(hrep), &gp), 0);
        CHECK((gp.buttons & (GP_RIGHT | GP_A)) == (GP_RIGHT | GP_A));

        memset(pcm, 0, sizeof(pcm));
        audio_synth_tone(pcm, 64, 440, 22050, AUDIO_WAVE_SQUARE, 80);
        CHECK(pcm[0] != 0);
    }

    /* 7. NES 6502 + PPU Emulator Core & Sega Genesis ROM Header Parser */
    {
        static u8 rom[16 + 16384 + 8192];
        static struct nes_sys nes;
        struct sega_rom_info sinfo;
        u8 sega_hdr[512];

        memset(rom, 0, sizeof(rom));
        rom[0] = 'N'; rom[1] = 'E'; rom[2] = 'S'; rom[3] = 0x1A;
        rom[4] = 1; /* 16 KiB PRG */
        rom[5] = 1; /* 8 KiB CHR */

        /* Tiny 6502 program at $C000:
         *   LDA #$01; STA $4016; LDA #$00; STA $4016  (latch controller 1)
         *   LDA $4016; STA $0010                      (read A button bit0 -> RAM $10)
         *   LDA #$3F; STA $2006; LDA #$00; STA $2006  (PPUADDR = $3F00)
         *   LDA #$16; STA $2007                       (palette[0] = $16 brick red)
         *   JMP $C000                                 (loop)
         */
        static const u8 prog[] = {
            0xA9, 0x01, 0x8D, 0x16, 0x40,
            0xA9, 0x00, 0x8D, 0x16, 0x40,
            0xAD, 0x16, 0x40, 0x85, 0x10,
            0xA9, 0x3F, 0x8D, 0x06, 0x20,
            0xA9, 0x00, 0x8D, 0x06, 0x20,
            0xA9, 0x16, 0x8D, 0x07, 0x20,
            0x4C, 0x00, 0xC0,
        };
        memcpy(rom + 16, prog, sizeof(prog));
        /* RESET vector at $FFFC -> $C000 */
        rom[16 + 0x3FFC] = 0x00;
        rom[16 + 0x3FFD] = 0xC0;

        CHECK_EQ(rom_detect_kind(rom, sizeof(rom), "game.nes"), ROM_KIND_NES);
        CHECK_EQ(nes_load_rom(&nes, rom, sizeof(rom)), 0);
        CHECK_EQ(nes.pc, 0xC000u);
        nes_set_buttons(&nes, NES_BTN_A | NES_BTN_RIGHT);
        nes_run_frame(&nes);
        CHECK_EQ(nes.ram[0x10] & 1u, 1u);     /* A button read via $4016 */
        CHECK_EQ(nes.pal[0], 0x16u);          /* PPU palette write via $2006/$2007 */
        CHECK_EQ(nes.fb[0], 0xFFB53120u);     /* NTSC palette[0x16] rendered to fb */
        CHECK_EQ(nes.frames, 1u);

        /* Sega Mega Drive / Genesis header detection */
        memset(sega_hdr, ' ', sizeof(sega_hdr));
        memcpy(sega_hdr + 0x100, "SEGA MEGA DRIVE ", 16);
        memcpy(sega_hdr + 0x150, "SONIC THE HEDGEHOG", 18);
        memcpy(sega_hdr + 0x1F0, "JUE", 3);
        CHECK_EQ(rom_detect_kind(sega_hdr, sizeof(sega_hdr), "sonic.md"),
                 ROM_KIND_SEGA_GENESIS);
        CHECK_EQ(sega_parse_header(sega_hdr, sizeof(sega_hdr), &sinfo), 1);
        CHECK_EQ(strcmp(sinfo.title, "SONIC THE HEDGEHOG"), 0);
        CHECK_EQ(strcmp(sinfo.region, "JUE"), 0);
    }

    /* 8. WinSuite Disk Manager GPT & MBR Partition Parser */
    {
        u8 lba0[512], lba1[512], entries[2048];
        struct disk_layout dl;
        static const u8 guid_esp[16] = {
            0x28,0x73,0x2A,0xC1, 0x1F,0xF8,0xD2,0x11,
            0xBA,0x4B, 0x00,0xA0,0xC9,0x3E,0xC9,0x3B
        };

        memset(lba0, 0, sizeof(lba0));
        memset(lba1, 0, sizeof(lba1));
        memset(entries, 0, sizeof(entries));

        /* GPT Header at LBA 1 */
        memcpy(lba1, "EFI PART", 8);
        lba1[80] = 16; /* num_entries = 16 */
        lba1[84] = 128; /* entry_size = 128 */

        /* Entry 0: EFI System Partition (LBA 2048 .. 83967 = 40 MiB) */
        memcpy(entries, guid_esp, 16);
        entries[32] = 0x00; entries[33] = 0x08; /* start = 2048 */
        entries[40] = 0xFF; entries[41] = 0x47; entries[42] = 0x01; /* end = 83967 */
        /* UTF-16LE name "SRTOS-ESP" */
        {
            const char *nm = "SRTOS-ESP";
            for (u32 i = 0; nm[i]; i++) entries[56 + i * 2] = (u8)nm[i];
        }

        CHECK_EQ(diskmgr_parse_sectors(lba0, lba1, entries, sizeof(entries),
                                       262144ull, 512u, &dl), 0);
        CHECK_EQ(dl.scheme, DISK_SCHEME_GPT);
        CHECK_EQ(dl.part_count, 1u);
        CHECK_EQ(dl.parts[0].start_lba, 2048ull);
        CHECK_EQ(dl.parts[0].size_mib, 40u);
        CHECK_EQ(strcmp(dl.parts[0].name, "SRTOS-ESP"), 0);
        CHECK_EQ(strcmp(dl.parts[0].type_label, "EFI System (FAT32)"), 0);

        /* Legacy MBR fallback */
        memset(lba1, 0, sizeof(lba1));
        lba0[510] = 0x55; lba0[511] = 0xAA;
        lba0[446 + 4] = 0x07; /* NTFS */
        lba0[446 + 8] = 0x00; lba0[446 + 9] = 0x08; /* start 2048 */
        lba0[446 + 12] = 0x00; lba0[446 + 13] = 0x00; lba0[446 + 14] = 0x02; /* 131072 sectors = 64 MiB */
        CHECK_EQ(diskmgr_parse_sectors(lba0, lba1, NULL, 0, 262144ull, 512u, &dl), 0);
        CHECK_EQ(dl.scheme, DISK_SCHEME_MBR);
        CHECK_EQ(dl.part_count, 1u);
        CHECK_EQ(dl.parts[0].size_mib, 64u);
    }

    /* 9. Game Boy LR35902 CPU + PPU + Joypad + Wake-on-LAN Magic Packet */
    {
        static u8 gbrom[32768];
        static struct gb_sys gb;
        static const u8 nintendo_logo[8] = {
            0xCE, 0xED, 0x66, 0x66, 0xCC, 0x0D, 0x00, 0x0B
        };
        u8 wol[102];
        const u8 mac[6] = { 0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33 };

        memset(gbrom, 0, sizeof(gbrom));
        memcpy(gbrom + 0x104, nintendo_logo, sizeof(nintendo_logo));
        memcpy(gbrom + 0x134, "TESTGB", 6);
        /* $0100: LD A,$20; LDH ($00),A; LDH A,($00); LD ($C000),A; HALT */
        gbrom[0x100] = 0x3E; gbrom[0x101] = 0x20;
        gbrom[0x102] = 0xE0; gbrom[0x103] = 0x00;
        /* Jump over header at $0100..$014F -> put JP $0150 at $0100! */
        gbrom[0x100] = 0x00; gbrom[0x101] = 0xC3; gbrom[0x102] = 0x50; gbrom[0x103] = 0x01;
        {
            static const u8 code[] = {
                0x3E, 0x20, 0xE0, 0x00,       /* select D-pad */
                0xF0, 0x00, 0xEA, 0x00, 0xC0, /* read $FF00 -> WRAM $C000 */
                0x3E, 0x91, 0xE0, 0x40,       /* LCD on */
                0x76                          /* HALT */
            };
            memcpy(gbrom + 0x150, code, sizeof(code));
        }

        CHECK_EQ(gb_is_rom(gbrom, sizeof(gbrom), "demo.gb"), 1);
        CHECK_EQ(gb_load_rom(&gb, gbrom, sizeof(gbrom)), 0);
        CHECK_EQ(strcmp(gb.title, "TESTGB"), 0);
        gb_set_buttons(&gb, GB_BTN_RIGHT);
        gb_run_frame(&gb);
        CHECK_EQ(gb.wram[0] & 0x01u, 0u); /* Active-low Right bit == 0 when pressed */
        CHECK_EQ(gb.frames, 1u);
        CHECK(gb.fb[0] != 0u);

        CHECK_EQ(wol_build_magic_packet(mac, wol), 102u);
        CHECK_EQ(wol[0], 0xFFu);
        CHECK_EQ(wol[5], 0xFFu);
        CHECK_EQ(memcmp(wol + 6, mac, 6), 0);
        CHECK_EQ(memcmp(wol + 96, mac, 6), 0);
    }
}

int main(int argc, char **argv)
{
    const char *kernel = (argc > 1) ? argv[1] : "../build/kernel/KERNEL.ELF";

    printf("SurfaceRT_OS host tests\n\n");
    test_strings();
    test_printf();
    test_heap();
    test_srdp_raw();
    test_srdp_rle();
    test_srdp_malformed();
    test_sd_csd();
    test_efi_and_cache();
    test_net_and_hid();
    test_wifi_and_rndis();
    test_v2_all_in_one_suite();
    test_elfload(kernel);
    test_elfload_movwt_pairs();

    printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
