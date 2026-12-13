/* SurfaceRT_OS - ARMv7 cache and TLB maintenance */
#include <srtos/arch.h>
#include <srtos/kernel.h>
#include <srtos/string.h>

void arm_ccsidr_decode(u32 ccsidr, u32 *line_shift, u32 *ways, u32 *sets,
                       u32 *way_shift)
{
    u32 w = ((ccsidr >> 3) & 0x3FFu) + 1u;
    u32 s = ((ccsidr >> 13) & 0x7FFFu) + 1u;
    *line_shift = (ccsidr & 7u) + 4u;
    *ways = w;
    *sets = s;
    *way_shift = (w > 1u) ? (u32)__builtin_clz(w - 1u) : 0u;
}

#ifndef SRTOS_HOST
#include <srtos/soc.h>

static u32 dcache_line_size(void)
{
    u32 ctr;
    __asm__ __volatile__("mrc p15, 0, %0, c0, c0, 1" : "=r"(ctr));
    return 4u << ((ctr >> 16) & 0xFu);
}

static u32 icache_line_size(void)
{
    u32 ctr;
    __asm__ __volatile__("mrc p15, 0, %0, c0, c0, 1" : "=r"(ctr));
    return 4u << (ctr & 0xFu);
}

static void dcache_setway_op(int clean, int invalidate)
{
    u32 clidr, loc, level;

    __asm__ __volatile__("mrc p15, 1, %0, c0, c0, 1" : "=r"(clidr));
    loc = (clidr >> 24) & 7u;
    for (level = 0; level < loc; level++) {
        u32 ctype = (clidr >> (level * 3u)) & 7u;
        u32 ccsidr, line_shift, ways, sets, way_shift, way, set;
        if (ctype < 2u) {
            continue;
        }
        __asm__ __volatile__("mcr p15, 2, %0, c0, c0, 0" : : "r"(level << 1));
        __asm__ __volatile__("isb");
        __asm__ __volatile__("mrc p15, 1, %0, c0, c0, 0" : "=r"(ccsidr));
        arm_ccsidr_decode(ccsidr, &line_shift, &ways, &sets, &way_shift);
        for (way = 0; way < ways; way++) {
            for (set = 0; set < sets; set++) {
                u32 sw = (level << 1) | (set << line_shift) | (way << way_shift);
                if (clean && invalidate) {
                    __asm__ __volatile__("mcr p15, 0, %0, c7, c14, 2" : : "r"(sw));
                } else if (clean) {
                    __asm__ __volatile__("mcr p15, 0, %0, c7, c10, 2" : : "r"(sw));
                } else if (invalidate) {
                    __asm__ __volatile__("mcr p15, 0, %0, c7, c6, 2" : : "r"(sw));
                }
            }
        }
    }
    __asm__ __volatile__("mcr p15, 2, %0, c0, c0, 0" : : "r"(0));
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("isb");
}

void cache_invalidate_all(void)
{
    __asm__ __volatile__("mcr p15, 0, %0, c7, c5, 0" : : "r"(0)); /* ICIALLU */
    __asm__ __volatile__("mcr p15, 0, %0, c7, c5, 6" : : "r"(0)); /* BPIALL  */
    dcache_setway_op(0, 1);
    __asm__ __volatile__("mcr p15, 0, %0, c8, c7, 0" : : "r"(0)); /* TLBIALL */
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("isb");
}

void dcache_clean_all(void)
{
    dcache_setway_op(1, 0);
}

void dcache_clean_invalidate_all(void)
{
    dcache_setway_op(1, 1);
}

void dcache_invalidate_all(void)
{
    /* Set/way invalidate only safe before caches are enabled; after enabling,
     * clean+invalidate avoids dropping dirty lines. */
    dcache_setway_op(0, 1);
}

void icache_invalidate_all(void)
{
    __asm__ __volatile__("mcr p15, 0, %0, c7, c5, 0" : : "r"(0));
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("isb");
}

void icache_invalidate_range(uptr start, uptr end)
{
    u32 line = icache_line_size();
    uptr p = start & ~((uptr)line - 1u);
    for (; p < end; p += line) {
        __asm__ __volatile__("mcr p15, 0, %0, c7, c5, 1" : : "r"(p));
    }
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("isb");
}

void dcache_clean_range(uptr start, uptr end)
{
    u32 line = dcache_line_size();
    uptr p = start & ~((uptr)line - 1u);
    for (; p < end; p += line) {
        __asm__ __volatile__("mcr p15, 0, %0, c7, c10, 1" : : "r"(p));
    }
    __asm__ __volatile__("dsb");
}

void dcache_invalidate_range(uptr start, uptr end)
{
    u32 line = dcache_line_size();
    uptr p = start & ~((uptr)line - 1u);
    for (; p < end; p += line) {
        __asm__ __volatile__("mcr p15, 0, %0, c7, c6, 1" : : "r"(p));
    }
    __asm__ __volatile__("dsb");
}

void dcache_clean_invalidate_range(uptr start, uptr end)
{
    u32 line = dcache_line_size();
    uptr p = start & ~((uptr)line - 1u);
    for (; p < end; p += line) {
        __asm__ __volatile__("mcr p15, 0, %0, c7, c14, 1" : : "r"(p));
    }
    __asm__ __volatile__("dsb");
}

void flush_cache_all(void)
{
    dcache_clean_all();
    icache_invalidate_all();
}

void cp15_barrier_sync(void)
{
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("isb");
}

void l2_cache_init(void)
{
#if defined(SRTOS_SOC_TEGRA30)
    volatile u32 *l2 = (volatile u32 *)TEGRA_L2C_BASE;
    u32 aux;

    l2[L2C_INV_WAY / 4] = 0xFFFFFFFFu;
    while (l2[L2C_INV_WAY / 4] != 0) {
    }
    aux = l2[L2C_AUX_CTRL / 4];
    aux &= ~0x00FF0000u; /* latency: keep the firmware value */
    aux |= (1u << 16);   /* 16-way associativity          */
    l2[L2C_AUX_CTRL / 4] = aux;
    l2[L2C_CTRL / 4] = L2C_CTRL_ENABLE;
    __asm__ __volatile__("dsb");
    pr_info("l2c: PL310 enabled (aux=0x%08x)\n", aux);
#else
    /* Cortex-A15: L2 lives inside the cluster and follows SCTLR.C. */
    __asm__ __volatile__("dsb");
    pr_info("l2c: integrated in %s cluster\n", PLATFORM_CPU_NAME);
#endif
}

#endif /* !SRTOS_HOST */
