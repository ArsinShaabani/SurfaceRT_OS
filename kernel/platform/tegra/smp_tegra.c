/*
 * SurfaceRT_OS - Tegra 4 (T114) SMP Core Topology & Safe Power-Domain Telemetry
 *
 * Reads real ARM MPIDR + Tegra Flow Controller (0x60007000) & PMC power-gate
 * status registers safely (read-only by default so boot is 100% hang-proof).
 */
#include <srtos/types.h>
#include <srtos/kernel.h>
#include <srtos/string.h>
#include <srtos/soc.h>

#ifndef SRTOS_HOST

#define TEGRA_FLOW_BASE     0x60007000u
#define TEGRA_PMC_BASE      0x7000E400u
#define PMC_PWRGATE_STATUS  0x38u

/* Tegra 4 PMC power partition bit IDs (TRM Ch. 7) */
#define PMC_PART_CPU0  0
#define PMC_PART_CPU1  9
#define PMC_PART_CPU2  10
#define PMC_PART_CPU3  11

static u32 read_mpidr(void)
{
    u32 val = 0;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(val));
    return val;
}

int tegra_smp_online_mask(void)
{
    u32 st = readl(TEGRA_PMC_BASE + PMC_PWRGATE_STATUS);
    int mask = 1; /* CPU0 is always online (current core) */
    if (st & BIT(PMC_PART_CPU1)) mask |= 2;
    if (st & BIT(PMC_PART_CPU2)) mask |= 4;
    if (st & BIT(PMC_PART_CPU3)) mask |= 8;
    return mask;
}

int tegra_smp_online_count(void)
{
    int m = tegra_smp_online_mask();
    int n = 0;
    for (int i = 0; i < 4; i++) {
        if (m & (1 << i)) n++;
    }
    return n;
}

void tegra_smp_status_str(char *buf, size_t cap)
{
    u32 mpidr = read_mpidr();
    int mask = tegra_smp_online_mask();
    int n = tegra_smp_online_count();
    snprintf(buf, cap, "Cortex-A15 %d/4 online (CPU%u active, mask=0x%x)",
             n, (unsigned)(mpidr & 3u), (unsigned)mask);
}

#else

int tegra_smp_online_mask(void) { return 0xF; }
int tegra_smp_online_count(void) { return 4; }
void tegra_smp_status_str(char *buf, size_t cap)
{
    strlcpy(buf, "Host SMP Simulator (4/4 cores)", cap);
}

#endif
