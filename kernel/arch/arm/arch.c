/* SurfaceRT_OS - ARMv7 boot hand-off from the UEFI loader */
#include <srtos/arch.h>
#include <srtos/kernel.h>
#include <srtos/string.h>
#include <srtos/mm.h>
#include <srtos/irq.h>
#include <srtos/clock.h>
#include <srtos/fb.h>

#include <srtos/soc.h>

void mmu_set_bootinfo(const struct srt_bootinfo *bi);
void cmdline_set_bootinfo(const struct srt_bootinfo *bi);
void uart_init_early(const struct srt_bootinfo *bi);
void kmain(const struct srt_bootinfo *bi);

void arm_early_init(const struct srt_bootinfo *bi, u32 magic)
{
    arm_vectors_install();
    if (bi && magic == SRT_BOOT_MAGIC && bi->magic == SRT_BOOT_MAGIC &&
        (bi->loader_flags & SRT_BOOT_FLAG_FB_VALID) && bi->fb.phys) {
        fb_init(&bi->fb);
        fb_register_console();
    }
    uart_init_early(bi);

    printk("\n");
    printk("                    SurfaceRT_OS " SRTOS_VERSION "\n");
    printk("     ARMv7 kernel for %s - %s\n", SRTOS_BOARD_NAME, SRTOS_SOC_NAME);
    printk("\n");

    if (magic != SRT_BOOT_MAGIC || !bi || bi->magic != SRT_BOOT_MAGIC) {
        panic("bad boot hand-off (magic 0x%08x, bootinfo %p)", magic, bi);
    }
    cmdline_set_bootinfo(bi);
    printk("boot: %s, bootinfo @ %p, cmdline \"%s\"\n", bi->loader_version, bi,
           bi->cmdline);
    printk("[boot 1/6] early fb0 & vectors ready (kernel @ %p)\n",
           arm_early_init);

    mmu_set_bootinfo(bi);
    printk("[boot 2/6] mmu_init...\n");
    mmu_init();
    printk("[boot 3/6] l2_cache_init...\n");
    l2_cache_init();
    printk("[boot 4/6] gic_init...\n");
    gic_init();
    printk("[boot 5/6] clock_init...\n");
    clock_init(bi);
    printk("[boot 6/6] entering kmain...\n");
    kmain(bi);
}
