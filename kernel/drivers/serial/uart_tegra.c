/*
 * SurfaceRT_OS - Tegra UART driver (debug console + shell input)
 *
 * Checks CAR clock & reset before touching 0x70006000 so an unclocked UART-A
 * (common on retail Surface 2 unless UART-A is enabled by firmware) never hangs
 * the APB bus.  Fixes MCR=0x03 (DTR|RTS, never 0x10 loopback) and standard 16x
 * NS16550 baud divisor.
 */
#include <srtos/types.h>
#include <srtos/kernel.h>
#include <srtos/console.h>
#include <srtos/irq.h>
#include <srtos/arch.h>
#include <srtos/string.h>
#include <srtos/soc.h>

#define UART_NUM 0
#define UART_BASE TEGRA_UART_BASE(UART_NUM)
#define UART_IRQ PLATFORM_IRQ_UART_A
#define RX_BUF_SIZE 512

static u32 g_uart_clk;
static int g_ready;
static volatile u32 g_rx_head, g_rx_tail;
static char g_rx_buf[RX_BUF_SIZE];
static struct console g_console;

static void uart_console_write(const char *s, u32 len);
static int uart_console_read(char *buf, u32 len);

static inline void uart_write_reg(u32 off, u32 v)
{
    writel(v, UART_BASE + off);
}

static inline u32 uart_read_reg(u32 off)
{
    return readl(UART_BASE + off);
}

static void uart_set_baud(u32 baud)
{
    u32 div, lcr;
    if (!g_uart_clk || !baud) {
        return;
    }
    /* Standard NS16550 / Tegra UART 16x oversampling divisor. */
    div = (g_uart_clk + 8u * baud) / (16u * baud);
    if (!div) {
        div = 1;
    }
    lcr = uart_read_reg(UART_LCR);
    uart_write_reg(UART_LCR, lcr | UART_LCR_DLAB);
    uart_write_reg(UART_THR, div & 0xFFu);        /* DLL */
    uart_write_reg(UART_IER, (div >> 8) & 0xFFu); /* DLM */
    uart_write_reg(UART_LCR, lcr & ~UART_LCR_DLAB);
}

void uart_init_early(const struct srt_bootinfo *bi)
{
    if (!tegra_dev_accessible(TEGRA_CLK_UARTA)) {
        g_ready = 0;
        return;
    }

    uart_write_reg(UART_IER, 0);
    if (bi && bi->uart_clock_hz) {
        g_uart_clk = (u32)bi->uart_clock_hz;
        uart_write_reg(UART_LCR, UART_LCR_8N1);
        uart_set_baud(115200);
    } else if ((uart_read_reg(UART_LCR) & 0x03u) == 0) {
        /* Firmware didn't initialize LCR; use Tegra 408 MHz / 16 fallback. */
        g_uart_clk = 408000000u;
        uart_write_reg(UART_LCR, UART_LCR_8N1);
        uart_set_baud(115200);
    } else {
        /* Preserve firmware's working DLL/DLM baud rate and just ensure 8N1. */
        uart_write_reg(UART_LCR, UART_LCR_8N1);
    }
    uart_write_reg(UART_FCR, UART_FCR_EN | UART_FCR_CLR_RX | UART_FCR_CLR_TX);
    uart_write_reg(UART_MCR, 0x03u); /* DTR | RTS (never bit 4 loopback!) */
    g_ready = 1;
    g_rx_head = g_rx_tail = 0;

    g_console.name = "uart0";
    g_console.write = uart_console_write;
    g_console.read = uart_console_read;
    console_register(&g_console);
}

void uart_putc(char c)
{
    int spin = 200000;
    if (!g_ready) {
        return;
    }
    while (!(uart_read_reg(UART_LSR) & UART_LSR_THRE) && spin-- > 0) {
    }
    uart_write_reg(UART_THR, (u32)(u8)c);
}

int uart_getc_nonblock(void)
{
    if (!g_ready || !(uart_read_reg(UART_LSR) & UART_LSR_DR)) {
        return -1;
    }
    return (int)(uart_read_reg(UART_RBR) & 0xFFu);
}

static void uart_console_write(const char *s, u32 len)
{
    u32 i;
    for (i = 0; i < len; i++) {
        if (s[i] == '\n') {
            uart_putc('\r');
        }
        uart_putc(s[i]);
    }
}

static int uart_console_read(char *buf, u32 len)
{
    u32 n = 0;
    u32 flags = irq_save();
    while (g_rx_tail != g_rx_head && n < len) {
        buf[n++] = g_rx_buf[g_rx_tail];
        g_rx_tail = (g_rx_tail + 1u) % RX_BUF_SIZE;
    }
    irq_restore(flags);
    return (int)n;
}

static void uart_irq_handler(int irq, void *arg)
{
    (void)irq;
    (void)arg;
    while (uart_read_reg(UART_LSR) & UART_LSR_DR) {
        char c = (char)(uart_read_reg(UART_RBR) & 0xFFu);
        u32 next = (g_rx_head + 1u) % RX_BUF_SIZE;
        if (next != g_rx_tail) {
            g_rx_buf[g_rx_head] = c;
            g_rx_head = next;
        }
    }
}

void uart_console_init(void)
{
    if (!g_ready) {
        pr_info("uart0: not clocked by firmware, using fb0 console\n");
        return;
    }
    irq_register(UART_IRQ, uart_irq_handler, 0);
    uart_write_reg(UART_IER, UART_IER_RDA);
    pr_info("uart0: 115200 8N1 (irq %d)\n", UART_IRQ);
}
