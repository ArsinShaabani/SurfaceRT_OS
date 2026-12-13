/*
 * SurfaceRT_OS - physical page allocator
 *
 * One bit per 4 KiB page covering up to 2 GiB (0x80000000..0x100000000).
 * Uses 64-bit address math throughout so a full 2 GiB board never overflows
 * 32-bit uptr at the 4 GiB boundary.
 */
#include <srtos/mm.h>
#include <srtos/kernel.h>
#include <srtos/arch.h>
#include <srtos/string.h>

#define MAX_PAGES (512u * 1024u) /* 2 GiB / 4 KiB = 524,288 pages (64 KiB bitmap) */
#define BITMAP_WORDS (MAX_PAGES / 32u)

static u32 page_bitmap[BITMAP_WORDS]; /* 1 = used or reserved */
static uptr g_base;
static u32 g_pages;
static u32 g_used;
static u32 g_reserved;

static inline int test_bit(u32 n)
{
    return (page_bitmap[n / 32u] >> (n % 32u)) & 1u;
}

static inline void set_bit(u32 n)
{
    page_bitmap[n / 32u] |= BIT(n % 32u);
}

static inline void clear_bit(u32 n)
{
    page_bitmap[n / 32u] &= ~BIT(n % 32u);
}

static void reserve_range(u64 start64, u64 stop64)
{
    u64 base64 = (u64)g_base;
    u64 top64 = base64 + (u64)g_pages * PAGE_SIZE;
    u32 p, p_end;

    if (stop64 <= base64 || start64 >= top64) {
        return;
    }
    if (start64 < base64) {
        start64 = base64;
    }
    if (stop64 > top64) {
        stop64 = top64;
    }
    start64 = start64 & ~((u64)PAGE_SIZE - 1ull);
    stop64 = (stop64 + PAGE_SIZE - 1ull) & ~((u64)PAGE_SIZE - 1ull);
    p = (u32)((start64 - base64) / PAGE_SIZE);
    p_end = (u32)((stop64 - base64) / PAGE_SIZE);
    if (p_end > g_pages) {
        p_end = g_pages;
    }
    for (; p < p_end; p++) {
        if (!test_bit(p)) {
            set_bit(p);
            g_reserved++;
        }
    }
}

void pmm_init(const struct srt_bootinfo *bi)
{
    u64 end = 0;
    u32 i, pages;

    memset(page_bitmap, 0xFF, sizeof(page_bitmap));
    g_reserved = 0;
    g_used = 0;

    if (!bi || !bi->mem_region_count) {
        g_base = 0x80000000u;
        g_pages = (512u * 1024u * 1024u) / PAGE_SIZE;
        for (i = 0; i < g_pages; i++) {
            clear_bit(i);
        }
        return;
    }

    g_base = (uptr)(bi->ram_base ? (bi->ram_base & ~(u64)(PAGE_SIZE - 1u))
                                 : 0x80000000ull);
    for (i = 0; i < bi->mem_region_count; i++) {
        const struct srt_mem_region *r = &bi->mem[i];
        if (r->type == SRT_MEM_USABLE || r->type == SRT_MEM_ACPI ||
            r->type == SRT_MEM_RUNTIME || r->type == SRT_MEM_FRAMEBUFFER ||
            r->type == SRT_MEM_RESERVED) {
            u64 e = r->base + r->size;
            if (e > 0x100000000ull) {
                e = 0x100000000ull;
            }
            if (e > end) {
                end = e;
            }
        }
    }
    if (end <= (u64)g_base) {
        g_base = 0x80000000u;
        end = (u64)g_base + 512ull * 1024ull * 1024ull;
    }
    pages = (u32)((end - (u64)g_base) / PAGE_SIZE);
    if (pages > MAX_PAGES) {
        pages = MAX_PAGES;
    }
    g_pages = pages;

    /* Mark everything free first, then reserve non-usable regions. */
    for (i = 0; i < g_pages; i++) {
        clear_bit(i);
    }
    for (i = 0; i < bi->mem_region_count; i++) {
        const struct srt_mem_region *r = &bi->mem[i];
        if (r->type == SRT_MEM_USABLE) {
            continue;
        }
        reserve_range(r->base, r->base + r->size);
    }

    /* Always reserve bootinfo, framebuffer, and kernel image. */
    reserve_range((u64)(uptr)bi,
                  (u64)(uptr)bi + (bi->size ? (u64)bi->size : (u64)sizeof(*bi)));
    if ((bi->loader_flags & SRT_BOOT_FLAG_FB_VALID) && bi->fb.phys) {
        u64 stride = bi->fb.stride ? bi->fb.stride : bi->fb.width;
        reserve_range(bi->fb.phys, bi->fb.phys + stride * bi->fb.height * 4ull);
    }
    if (bi->kernel_phys_base && bi->kernel_size) {
        reserve_range(bi->kernel_phys_base,
                      bi->kernel_phys_base + bi->kernel_size);
    }
    if (bi->wifi_fw_phys && bi->wifi_fw_size) {
        reserve_range(bi->wifi_fw_phys, bi->wifi_fw_phys + bi->wifi_fw_size);
    }
    if (bi->wifi_cfg_phys && bi->wifi_cfg_size) {
        reserve_range(bi->wifi_cfg_phys, bi->wifi_cfg_phys + bi->wifi_cfg_size);
    }
    {
        extern char __kernel_start[], __kernel_end[];
        reserve_range((u64)(uptr)__kernel_start, (u64)(uptr)__kernel_end);
        printk("pmm: kernel image 0x%08x-0x%08x reserved\n",
               (u32)(uptr)__kernel_start, (u32)(uptr)__kernel_end);
    }
    printk("pmm: %u pages (%u MiB) from 0x%08x, %u reserved\n", g_pages,
           g_pages * 4u / 1024u, (u32)g_base, g_reserved);
}

void *pmm_alloc_pages_align(u32 count, u32 align)
{
    u32 run = 0, i, step = align / PAGE_SIZE;

    if (!count || !step) {
        return 0;
    }
    for (i = 0; i < g_pages; i++) {
        if (test_bit(i)) {
            run = 0;
            continue;
        }
        if (run == 0 && (i % step)) {
            continue;
        }
        if (++run == count) {
            u32 start = i + 1u - count;
            u32 k;
            for (k = start; k <= i; k++) {
                set_bit(k);
            }
            g_used += count;
            return (void *)(g_base + (uptr)start * PAGE_SIZE);
        }
    }
    return 0;
}

void *pmm_alloc_pages(u32 count)
{
    return pmm_alloc_pages_align(count, PAGE_SIZE);
}

void *pmm_alloc_zeroed(u32 count)
{
    void *p = pmm_alloc_pages(count);
    if (p) {
        memset(p, 0, count * PAGE_SIZE);
    }
    return p;
}

void pmm_free_pages(void *addr, u32 count)
{
    uptr a = (uptr)addr;
    u32 i, idx;

    if (!addr || a < g_base) {
        return;
    }
    idx = (u32)((a - g_base) / PAGE_SIZE);
    for (i = 0; i < count && idx + i < g_pages; i++) {
        if (test_bit(idx + i)) {
            clear_bit(idx + i);
            if (g_used) {
                g_used--;
            }
        }
    }
}

u32 pmm_total_pages(void)
{
    return g_pages;
}

u32 pmm_free_page_count(void)
{
    return (g_pages > g_used + g_reserved) ? (g_pages - g_used - g_reserved) : 0;
}

void pmm_dump_stats(void)
{
    printk("pmm: %u pages total, %u used, %u reserved, %u free (%u MiB free)\n",
           g_pages, g_used, g_reserved, pmm_free_page_count(),
           pmm_free_page_count() * 4u / 1024u);
}
