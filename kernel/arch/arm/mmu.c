/*
 * SurfaceRT_OS - ARMv7 short-descriptor MMU setup (1 MiB identity sections)
 *
 *   domain 0: normal memory (RAM WB/WA; framebuffer NC/Write-Combining)
 *   domain 1: device memory (MMIO below 0x80000000)
 */
#include <srtos/arch.h>
#include <srtos/kernel.h>
#include <srtos/mm.h>
#include <srtos/string.h>
#include <srtos/soc.h>

#define SECTION_SHIFT 20
#define SECTION_SIZE (1u << SECTION_SHIFT)
#define DESC_SECTION 0x2u

static u32 l1_table[4096] __aligned(16384);
static const struct srt_bootinfo *g_bi;
static u64 g_ram_top = 0x100000000ull;

u32 *mmu_l1_table(void)
{
    return l1_table;
}

void mmu_map_section(uptr vaddr, uptr paddr, u32 attrs)
{
    u32 idx = (u32)(vaddr >> SECTION_SHIFT);
    if (idx >= 4096) {
        return;
    }
    l1_table[idx] = ((u32)paddr & 0xFFF00000u) | (attrs & MMU_ATTR_MASK) |
                    DESC_SECTION;
}

static void map_section_range(u64 start, u64 end, u32 attrs)
{
    u32 s0, s1, idx;
    if (end <= start) {
        return;
    }
    s0 = (u32)(start >> SECTION_SHIFT);
    s1 = (u32)((end + (SECTION_SIZE - 1ull)) >> SECTION_SHIFT);
    if (s1 > 4096u) {
        s1 = 4096u;
    }
    for (idx = s0; idx < s1; idx++) {
        u32 paddr = idx << SECTION_SHIFT;
        l1_table[idx] = (paddr & 0xFFF00000u) | (attrs & MMU_ATTR_MASK) |
                        DESC_SECTION;
    }
}

int mmu_init(void)
{
    u32 sctlr;
    u64 max_ram = TEGRA_RAM_BASE + 0x20000000ull; /* fallback 512 MiB */

    memset(l1_table, 0, sizeof(l1_table));

    /* Everything below 0x80000000 is MMIO / APB / Host1x on Tegra 3 & 4. */
    map_section_range(0x00000000ull, (u64)TEGRA_RAM_BASE, MMU_ATTR_DEVICE);

    if (g_bi && g_bi->mem_region_count) {
        u32 i;
        max_ram = TEGRA_RAM_BASE;
        /* Pass 1: map all RAM/firmware regions as cacheable normal memory. */
        for (i = 0; i < g_bi->mem_region_count; i++) {
            const struct srt_mem_region *r = &g_bi->mem[i];
            u64 start = r->base;
            u64 end = r->base + r->size;
            if (end <= (u64)TEGRA_RAM_BASE) {
                continue;
            }
            if (start < (u64)TEGRA_RAM_BASE) {
                start = (u64)TEGRA_RAM_BASE;
            }
            if (end > 0x100000000ull) {
                end = 0x100000000ull;
            }
            if (r->type == SRT_MEM_DEVICE) {
                map_section_range(start, end, MMU_ATTR_DEVICE);
            } else {
                map_section_range(start, end, MMU_ATTR_NORMAL_WB);
                if (end > max_ram) {
                    max_ram = end;
                }
            }
        }
        /* Pass 2: map framebuffer regions as Normal Non-Cacheable so scanout
         * updates appear on the panel immediately without D-cache stalls. */
        for (i = 0; i < g_bi->mem_region_count; i++) {
            const struct srt_mem_region *r = &g_bi->mem[i];
            if (r->type == SRT_MEM_FRAMEBUFFER && r->base >= (u64)TEGRA_RAM_BASE) {
                u64 end = r->base + r->size;
                if (end > 0x100000000ull) {
                    end = 0x100000000ull;
                }
                map_section_range(r->base, end, MMU_ATTR_NORMAL_NC);
            }
        }
    } else {
        map_section_range((u64)TEGRA_RAM_BASE, 0x100000000ull, MMU_ATTR_NORMAL_WB);
        max_ram = 0x100000000ull;
    }

    /* Guarantee the running kernel image and bootinfo are mapped WB even if
     * the firmware memory map was noisy or sparse. */
    {
        extern char __kernel_start[], __kernel_end[];
        u64 kstart = (u64)(uptr)__kernel_start;
        u64 kend = (u64)(uptr)__kernel_end;
        if (kstart >= (u64)TEGRA_RAM_BASE && kend > kstart && kend <= 0x100000000ull) {
            map_section_range(kstart, kend, MMU_ATTR_NORMAL_WB);
            if (kend > max_ram) {
                max_ram = kend;
            }
        }
        if (g_bi) {
            u64 bstart = (u64)(uptr)g_bi;
            u64 bend = bstart + (g_bi->size ? (u64)g_bi->size : (u64)sizeof(*g_bi));
            if (bstart >= (u64)TEGRA_RAM_BASE && bend <= 0x100000000ull) {
                map_section_range(bstart, bend, MMU_ATTR_NORMAL_WB);
                if (bend > max_ram) {
                    max_ram = bend;
                }
            }
            if (g_bi->kernel_phys_base >= (u64)TEGRA_RAM_BASE && g_bi->kernel_size) {
                u64 pstart = g_bi->kernel_phys_base;
                u64 pend = pstart + g_bi->kernel_size;
                if (pend <= 0x100000000ull) {
                    map_section_range(pstart, pend, MMU_ATTR_NORMAL_WB);
                    if (pend > max_ram) {
                        max_ram = pend;
                    }
                }
            }
            if (g_bi->wifi_fw_phys >= (u64)TEGRA_RAM_BASE && g_bi->wifi_fw_size) {
                u64 fend = g_bi->wifi_fw_phys + g_bi->wifi_fw_size;
                if (fend <= 0x100000000ull) {
                    map_section_range(g_bi->wifi_fw_phys, fend, MMU_ATTR_NORMAL_WB);
                    if (fend > max_ram) {
                        max_ram = fend;
                    }
                }
            }
            if (g_bi->wifi_cfg_phys >= (u64)TEGRA_RAM_BASE && g_bi->wifi_cfg_size) {
                u64 cend = g_bi->wifi_cfg_phys + g_bi->wifi_cfg_size;
                if (cend <= 0x100000000ull) {
                    map_section_range(g_bi->wifi_cfg_phys, cend, MMU_ATTR_NORMAL_WB);
                    if (cend > max_ram) {
                        max_ram = cend;
                    }
                }
            }
        }
    }

    if (g_bi && (g_bi->loader_flags & SRT_BOOT_FLAG_FB_VALID) && g_bi->fb.phys) {
        u64 fb_end = g_bi->fb.phys +
                     (u64)(g_bi->fb.stride ? g_bi->fb.stride : g_bi->fb.width) *
                         g_bi->fb.height * 4ull;
        if (g_bi->fb.phys >= (u64)TEGRA_RAM_BASE && fb_end <= 0x100000000ull) {
            map_section_range(g_bi->fb.phys, fb_end, MMU_ATTR_NORMAL_NC);
        }
    }
    g_ram_top = max_ram;

    /* Caches are currently disabled; flush any stale dirty lines and wipe
     * I-cache / branch predictor / TLBs cleanly before enabling MMU. */
    cache_invalidate_all();

    __asm__ __volatile__("mcr p15, 0, %0, c2, c0, 2" : : "r"(0)); /* TTBCR */
    __asm__ __volatile__("mcr p15, 0, %0, c2, c0, 0" : : "r"((u32)l1_table));
    __asm__ __volatile__("mcr p15, 0, %0, c3, c0, 0" : : "r"(0x00000005u));
    __asm__ __volatile__("isb");
    __asm__ __volatile__("mcr p15, 0, %0, c8, c7, 0" : : "r"(0)); /* TLBIALL */
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("isb");

    __asm__ __volatile__("mrc p15, 0, %0, c1, c0, 0" : "=r"(sctlr));
    sctlr |= (1u << 0) |   /* M: MMU */
             (1u << 2) |   /* C: data cache */
             (1u << 11) |  /* Z: branch prediction */
             (1u << 12) |  /* I: instruction cache */
             (1u << 22);   /* U: unaligned normal memory access */
    sctlr &= ~((1u << 1) | (1u << 13)); /* A=0, V=0 (VBAR active) */
    __asm__ __volatile__("mcr p15, 0, %0, c1, c0, 0" : : "r"(sctlr));
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("isb");

    pr_info("mmu: 1 MiB sections, sctlr=0x%08x, l1=0x%08x\n", sctlr,
            (u32)(uptr)l1_table);
    return 0;
}

void mmu_switch(u32 *table)
{
    __asm__ __volatile__("mcr p15, 0, %0, c2, c0, 0" : : "r"((u32)(uptr)table));
    __asm__ __volatile__("mcr p15, 0, %0, c8, c7, 0" : : "r"(0));
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("isb");
}

void mmu_set_bootinfo(const struct srt_bootinfo *bi)
{
    g_bi = bi;
}

void mmu_dump(void)
{
    u32 i, mapped = 0;
    printk("mmu: l1 table @ 0x%08x\n", (u32)(uptr)l1_table);
    for (i = 0; i < 4096; i++) {
        if (l1_table[i]) {
            mapped++;
        }
    }
    printk("mmu: %u of 4096 sections mapped (%u MiB)\n", mapped, mapped);
    printk("mmu: ram [0x%08x..0x%llx) normal WB (fb NC)\n", TEGRA_RAM_BASE,
           (unsigned long long)g_ram_top);
    printk("mmu: mmio [0x00000000..0x%08x) device\n", TEGRA_RAM_BASE);
}
