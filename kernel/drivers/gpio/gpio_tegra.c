/*
 * SurfaceRT_OS - Tegra GPIO controller (8 banks x 4 ports x 8 pins = 256 pins)
 *
 * Uses Tegra's atomic masked write registers (GPIO_MSK_CNF/OE/OUT at +0x80/+0x90/+0xA0)
 * so modifying one pin never races or clobbers sibling pins on the same port.
 */
#include <srtos/gpio.h>
#include <srtos/kernel.h>
#include <srtos/string.h>
#include <srtos/soc.h>

#define GPIO_PORTS_TOTAL 32
#define PINS_PER_PORT    8
#define GPIO_MAX_PINS    (GPIO_PORTS_TOTAL * PINS_PER_PORT) /* 256 */

static u8 g_owner[GPIO_MAX_PINS];

static inline uptr pin_reg(int pin, u32 base_off)
{
    u32 bank = (u32)pin >> 5;
    u32 port = ((u32)pin >> 3) & 3u;
    return TEGRA_GPIO_BASE + (uptr)bank * 0x100u + (uptr)base_off + (uptr)port * 4u;
}

static inline void gpio_mask_write(int pin, u32 msk_off, int val)
{
    u32 bit = (u32)pin & 7u;
    u32 v = (1u << (bit + 8u)) | ((val ? 1u : 0u) << bit);
    writel(v, pin_reg(pin, msk_off));
}

int gpio_init(void)
{
    memset(g_owner, 0, sizeof(g_owner));
    pr_info("gpio: %d pins (8 banks) at 0x%08x\n", GPIO_MAX_PINS,
            TEGRA_GPIO_BASE);
    return 0;
}

int gpio_request(int pin, const char *owner)
{
    if (pin < 0 || pin >= GPIO_MAX_PINS) {
        return -1;
    }
    if (g_owner[pin] && owner) {
        return -1;
    }
    if (owner) {
        g_owner[pin] = 1;
    }
    return 0;
}

void gpio_free(int pin)
{
    if (pin >= 0 && pin < GPIO_MAX_PINS) {
        g_owner[pin] = 0;
    }
}

void gpio_set_value(int pin, int value)
{
    if (pin < 0 || pin >= GPIO_MAX_PINS) {
        return;
    }
    gpio_mask_write(pin, GPIO_MSK_CNF, 1);
    gpio_mask_write(pin, GPIO_MSK_OUT, value ? 1 : 0);
}

int gpio_direction_output(int pin, int value)
{
    if (pin < 0 || pin >= GPIO_MAX_PINS) {
        return -1;
    }
    gpio_set_value(pin, value);
    gpio_mask_write(pin, GPIO_MSK_OE, 1);
    return 0;
}

int gpio_direction_input(int pin)
{
    if (pin < 0 || pin >= GPIO_MAX_PINS) {
        return -1;
    }
    gpio_mask_write(pin, GPIO_MSK_CNF, 1);
    gpio_mask_write(pin, GPIO_MSK_OE, 0);
    return 0;
}

int gpio_get_value(int pin)
{
    if (pin < 0 || pin >= GPIO_MAX_PINS) {
        return -1;
    }
    return (readl(pin_reg(pin, GPIO_IN)) >> ((u32)pin & 7u)) & 1u;
}

void gpio_dump(void)
{
    int b, p;
    for (b = 0; b < TEGRA_GPIO_BANKS; b++) {
        for (p = 0; p < 4; p++) {
            uptr off = (uptr)b * 0x100u + (uptr)p * 4u;
            u32 cnf = readl(TEGRA_GPIO_BASE + off + GPIO_CNF) & 0xFFu;
            if (!cnf) {
                continue;
            }
            printk("gpio B%d.P%d: cnf=0x%02x oe=0x%02x out=0x%02x in=0x%02x\n",
                   b, p, cnf,
                   readl(TEGRA_GPIO_BASE + off + GPIO_OE) & 0xFFu,
                   readl(TEGRA_GPIO_BASE + off + GPIO_OUT) & 0xFFu,
                   readl(TEGRA_GPIO_BASE + off + GPIO_IN) & 0xFFu);
        }
    }
}

void buttons_poll_dump(void)
{
#ifdef PLATFORM_GPIO_BTN_POWER
    printk("buttons (Surface 2): Power=%d Win=%d VolUp=%d VolDn=%d Hall=%d\n",
           gpio_get_value(PLATFORM_GPIO_BTN_POWER),
           gpio_get_value(PLATFORM_GPIO_BTN_WIN),
           gpio_get_value(PLATFORM_GPIO_BTN_VOLUP),
           gpio_get_value(PLATFORM_GPIO_BTN_VOLDN),
           gpio_get_value(PLATFORM_GPIO_HALL));
#else
    printk("buttons: board button GPIOs not mapped for %s\n", SRTOS_BOARD_NAME);
#endif
}
