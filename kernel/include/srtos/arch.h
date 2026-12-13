/* SurfaceRT_OS - ARM architecture helpers */
#ifndef SRTOS_ARCH_H
#define SRTOS_ARCH_H

#include <srtos/types.h>
#include <srtos/bootinfo.h>

void arm_early_init(const struct srt_bootinfo *bi, u32 magic);
void arm_vectors_install(void);
void arm_switch_context(u32 **save_sp, u32 *new_sp);
void arm_thread_trampoline(void);
u32 arm_cpu_id(void);

int mmu_init(void);
void mmu_dump(void);
void mmu_map_section(uptr vaddr, uptr paddr, u32 attrs);
void mmu_switch(u32 *table);

u32 *mmu_l1_table(void);

/* memory attributes (ARMv7 short-descriptor 1 MiB sections) */
#define MMU_ATTR_NORMAL_WB 0x0001140Eu /* TEX=1 C=1 B=1 S=1, AP=01, Dom 0 */
#define MMU_ATTR_NORMAL_NC 0x00011412u /* TEX=1 C=0 B=0 S=1 XN=1, Dom 0   */
#define MMU_ATTR_NORMAL_WT 0x0001040Au /* TEX=0 C=1 B=0 S=1, AP=01, Dom 0 */
#define MMU_ATTR_DEVICE    0x00000436u /* TEX=0 C=0 B=1 XN=1, AP=01, Dom 1 */
#define MMU_ATTR_STRONGLY_ORDERED 0x00000432u
#define MMU_ATTR_MASK      0x000FFFFCu

void arm_ccsidr_decode(u32 ccsidr, u32 *line_shift, u32 *ways, u32 *sets,
                       u32 *way_shift);
void cache_invalidate_all(void);
void dcache_clean_all(void);
void dcache_clean_invalidate_all(void);
void dcache_invalidate_all(void);
void icache_invalidate_all(void);
void icache_invalidate_range(uptr start, uptr end);
void dcache_clean_range(uptr start, uptr end);
void dcache_invalidate_range(uptr start, uptr end);
void dcache_clean_invalidate_range(uptr start, uptr end);
void flush_cache_all(void);
void cp15_barrier_sync(void);
void l2_cache_init(void);

static inline u32 arm_read_cpsr(void)
{
    u32 v;
    __asm__ __volatile__("mrs %0, cpsr" : "=r"(v));
    return v;
}

static inline u32 arm_read_spsr(void)
{
    u32 v;
    __asm__ __volatile__("mrs %0, spsr" : "=r"(v));
    return v;
}

static inline void wfi(void) { __asm__ __volatile__("wfi"); }
static inline void wfe(void) { __asm__ __volatile__("wfe"); }
static inline void sev(void) { __asm__ __volatile__("sev"); }

static inline u32 arm_irq_save(void)
{
    u32 f;
    __asm__ __volatile__("mrs %0, cpsr\n\tcpsid i" : "=r"(f) : : "memory");
    return f;
}

static inline void arm_irq_restore(u32 f)
{
    __asm__ __volatile__("msr cpsr_c, %0" : : "r"(f) : "memory");
}

#endif
