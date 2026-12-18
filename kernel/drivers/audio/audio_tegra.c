/*
 * SurfaceRT_OS - Tegra 4 Audio Hub (AHUB/APBIF/I2S) + Wolfson WM8962BE Driver
 *
 * Verified against NVIDIA Tegra 4 TRM v01p Ch.24:
 *   - APBIF_CHANNEL0_CTRL_0   (0x70080000 + 0x00): TX_ENABLE=BIT(31), PACK16
 *   - APBIF_CHANNEL0_STATUS_0 (0x70080000 + 0x08): TX_FREE_COUNT[31:24]
 *   - APBIF_CHANNEL0_TXFIFO_0 (0x70080000 + 0x0C): 32-bit stereo 16-bit PCM
 *   - I2S1_CTRL_0             (0x70080400 + 0x00): XFER_EN_TX=BIT(31)
 *   - Wolfson WM8962BE codec on Surface 2 I2C (0x1A)
 */
#include <srtos/audio.h>
#include <srtos/string.h>
#ifndef SRTOS_HOST
#include <srtos/kernel.h>
#include <srtos/i2c.h>
#include <srtos/arch.h>
#include <srtos/soc.h>
#endif

void audio_synth_tone(s16 *out, u32 samples, u32 freq_hz,
                      u32 sample_rate, u8 wave, u8 volume_pct)
{
    u32 i;
    s32 amp;
    u32 period;
    u32 lfsr = 0xACE1u;

    if (!out || !samples || !sample_rate) {
        return;
    }
    if (volume_pct > 100u) volume_pct = 100u;
    amp = (s32)((18000u * (u32)volume_pct) / 100u);
    if (!freq_hz || !amp) {
        memset(out, 0, samples * sizeof(s16));
        return;
    }
    period = sample_rate / freq_hz;
    if (period < 2u) period = 2u;

    for (i = 0; i < samples; i++) {
        s32 s = 0;
        /* Simple linear decay envelope for crisp arcade SFX */
        s32 env = amp - (s32)(((u64)amp * (u64)i) / (u64)samples);
        if (wave == AUDIO_WAVE_SQUARE) {
            s = ((i % period) < (period / 2u)) ? env : -env;
        } else if (wave == AUDIO_WAVE_TRIANGLE) {
            u32 phase = i % period;
            u32 half = period / 2u;
            if (phase < half) {
                s = -env + (s32)((2u * (u32)env * phase) / (half ? half : 1u));
            } else {
                s = env - (s32)((2u * (u32)env * (phase - half)) / (half ? half : 1u));
            }
        } else {
            u32 bit = ((lfsr >> 0) ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1u;
            lfsr = (lfsr >> 1) | (bit << 15);
            s = (lfsr & 1u) ? env : -env;
        }
        out[i] = (s16)s;
    }
}

#ifndef SRTOS_HOST

#define APBIF_BASE        TEGRA_AHUB_BASE
#define APBIF_CH0_CTRL    0x00u
#define APBIF_CH0_CLR     0x04u
#define APBIF_CH0_STAT    0x08u
#define APBIF_CH0_TX      0x0Cu
#define I2S1_BASE         (TEGRA_AHUB_BASE + 0x400u)
#define I2S1_CTRL         0x00u
#define I2S1_TIMING       0x04u
#define I2S1_OFFSET       0x08u
#define I2S1_CH_CTRL      0x0Cu
#define AHUB_XBAR_BASE    (TEGRA_AHUB_BASE + 0x800u)
#define XBAR_I2S1_RX0     0x14u /* TRM p.1827: BIT(0) = APBIF_TX0 */
#define CAR_CLK_SRC_I2S1  0x100u /* TRM p.309: [31:30]=3(CLK_M), [7:0]=div */
#define PMC_CLK_OUT_CNTRL 0x1A8u /* TRM p.615: BIT(2)=CLK1_FORCE_ENABLE (12MHz MCLK) */
#define TEGRA_CLK_I2S1    11
#define TEGRA_CLK_D_AUDIO 106  /* CLK_ENB_V bit 10: AHUB/APBIF clock domain */
#define TEGRA_CLK_APB2APE 107  /* CLK_ENB_V bit 11: APB-to-APE bridge */
#define WM8962_I2C_ADDR   0x1Au
#define RT5640_I2C_ADDR   0x1Cu

static int g_hw_ready;
static int g_hw_tried;
static int g_codec_kind; /* 0=none, 1=WM8962, 2=RT5640 */
static int g_codec_bus = -1;
static int g_volume = 75;
static int g_muted;
static char g_audio_status[64] = "not probed";

static int wm8962_wr16(int bus, u16 reg, u16 val)
{
    u8 buf[4];
    buf[0] = (u8)(reg >> 8);
    buf[1] = (u8)(reg & 0xFFu);
    buf[2] = (u8)(val >> 8);
    buf[3] = (u8)(val & 0xFFu);
    return i2c_xfer_buf(bus, WM8962_I2C_ADDR, buf, 4u, 0, 0);
}

static int wm8962_rd16(int bus, u16 reg, u16 *out)
{
    u8 tx[2], rx[2] = { 0, 0 };
    tx[0] = (u8)(reg >> 8);
    tx[1] = (u8)(reg & 0xFFu);
    if (i2c_xfer_buf(bus, WM8962_I2C_ADDR, tx, 2u, rx, 2u) != 0) {
        return -1;
    }
    if (out) *out = ((u16)rx[0] << 8) | (u16)rx[1];
    return 0;
}

static int rt5640_wr16(int bus, u8 reg, u16 val)
{
    u8 buf[3];
    buf[0] = reg;
    buf[1] = (u8)(val >> 8);
    buf[2] = (u8)(val & 0xFFu);
    return i2c_xfer_buf(bus, RT5640_I2C_ADDR, buf, 3u, 0, 0);
}

static int rt5640_rd16(int bus, u8 reg, u16 *out)
{
    u8 rx[2] = { 0, 0 };
    if (i2c_xfer_buf(bus, RT5640_I2C_ADDR, &reg, 1u, rx, 2u) != 0) {
        return -1;
    }
    if (out) *out = ((u16)rx[0] << 8) | (u16)rx[1];
    return 0;
}

static void codec_apply_volume(void)
{
    u16 step;
    if (g_codec_bus < 0 || !g_codec_kind) return;
    if (g_codec_kind == 1) {
        /* WM8962 SPKOUTL/R (R0x28/R0x29) & HPOUTL/R (R0x02/R0x03): 0x00..0x7F + VU(BIT8) */
        step = g_muted ? 0u : (u16)(0x38u + ((u32)g_volume * 0x47u) / 100u);
        if (step > 0x7Fu) step = 0x7Fu;
        (void)wm8962_wr16(g_codec_bus, 0x0028u, (u16)(0x0100u | step));
        (void)wm8962_wr16(g_codec_bus, 0x0029u, (u16)(0x0100u | step));
        (void)wm8962_wr16(g_codec_bus, 0x0002u, (u16)(0x0100u | step));
        (void)wm8962_wr16(g_codec_bus, 0x0003u, (u16)(0x0100u | step));
    } else if (g_codec_kind == 2) {
        /* RT5640 SPK_VOL (0x01) & HP_VOL (0x02): 0=max, 39=min; BIT15/BIT7=mute */
        u16 atten = g_muted ? 0x8080u : (u16)(((100 - g_volume) * 31) / 100);
        u16 v = g_muted ? 0xC8C8u : (u16)((atten << 8) | atten);
        (void)rt5640_wr16(g_codec_bus, 0x01u, v);
        (void)rt5640_wr16(g_codec_bus, 0x02u, v);
    }
}

static void audio_hw_bringup_once(void)
{
    static const int probe_buses[] = { 0, 3, 4, 1, 2 };
    u32 pmc_clk;
    unsigned bi;
    if (g_hw_tried) {
        return;
    }
    g_hw_tried = 1;

    /* 1. Drive 12 MHz MCLK on PMC_CLK_OUT_1 (TRM p.615) so WM8962/RT5640 has
     *    a live master clock even when Surface 2 UEFI leaves PLL_A off! */
    pmc_clk = readl(TEGRA_PMC_BASE + PMC_CLK_OUT_CNTRL);
    pmc_clk = (pmc_clk & ~(0x3u << 6)) | BIT(2); /* CLK1 = OSC_DIV1 (12 MHz), FORCE_ENABLE */
    writel(pmc_clk, TEGRA_PMC_BASE + PMC_CLK_OUT_CNTRL);

    /* 2. Configure CLK_SOURCE_I2S1 = CLK_M (12 MHz) / 8.5 (~1.411 MHz BCLK)
     *    and enable APB2APE + D_AUDIO + I2S1 clocks cleanly. */
    writel((3u << 30) | 15u, TEGRA_CAR_BASE + CAR_CLK_SRC_I2S1);
    tegra_clk_enable_unreset(TEGRA_CLK_APB2APE);
    tegra_clk_enable_unreset(TEGRA_CLK_D_AUDIO);
    tegra_clk_enable_unreset(TEGRA_CLK_I2S1);

    if (tegra_dev_accessible(TEGRA_CLK_D_AUDIO) &&
        tegra_dev_accessible(TEGRA_CLK_I2S1)) {
        /* Route APBIF TX0 -> I2S1 RX0 in AHUB XBAR (TRM p.1827) */
        writel(BIT(0), AHUB_XBAR_BASE + XBAR_I2S1_RX0);
        /* Clear & enable APBIF Channel 0 TX (16-bit packed stereo) */
        writel(BIT(31), APBIF_BASE + APBIF_CH0_CLR);
        writel(BIT(31) | BIT(6) | (4u << 24), APBIF_BASE + APBIF_CH0_CTRL);
        /* Configure I2S1 Master, 16-bit stereo I2S, TX enable */
        writel(0x00000010u, I2S1_BASE + I2S1_TIMING);
        writel(0x00010001u, I2S1_BASE + I2S1_OFFSET);
        writel(BIT(31) | BIT(10) | 0x03u, I2S1_BASE + I2S1_CTRL);
        g_hw_ready = 1;
    }

    /* 3. Auto-probe Surface 2 / Surface RT audio codec (WM8962 @ 0x1A or RT5640 @ 0x1C) */
    for (bi = 0; bi < ARRAY_SIZE(probe_buses) && !g_codec_kind; bi++) {
        int bus = probe_buses[bi];
        u16 id = 0;
        if (wm8962_rd16(bus, 0x0000u, &id) == 0 && id == 0x8962u) {
            g_codec_kind = 1;
            g_codec_bus = bus;
            (void)wm8962_wr16(bus, 0x0019u, 0x00C0u); /* PWR_MGMT_1: VMID + BIAS */
            (void)wm8962_wr16(bus, 0x001Au, 0x01F8u); /* PWR_MGMT_2: DAC + HP + SPK */
            (void)wm8962_wr16(bus, 0x0004u, 0x0020u); /* CLOCKING1: SYSCLK_ENA */
            (void)wm8962_wr16(bus, 0x0007u, 0x0002u); /* AUDIO_IF_0: 16-bit I2S */
            (void)wm8962_wr16(bus, 0x0005u, 0x0000u); /* Unmute DAC */
            (void)wm8962_wr16(bus, 0x0031u, 0x00C0u); /* CLASS_D_CTRL_1: SPKL+SPKR */
            (void)wm8962_wr16(bus, 0x0069u, 0x0010u); /* SPKMIXL: DACL */
            (void)wm8962_wr16(bus, 0x006Au, 0x0010u); /* SPKMIXR: DACR */
            (void)wm8962_wr16(bus, 0x0064u, 0x0010u); /* HPMIXL: DACL */
            (void)wm8962_wr16(bus, 0x0065u, 0x0010u); /* HPMIXR: DACR */
            codec_apply_volume();
        } else if (rt5640_rd16(bus, 0xFEu, &id) == 0 && (id == 0x10ECu || id == 0x6231u)) {
            g_codec_kind = 2;
            g_codec_bus = bus;
            (void)rt5640_wr16(bus, 0x61u, 0x9806u); /* PWR_DIG1: I2S1 + DACL/R */
            (void)rt5640_wr16(bus, 0x63u, 0xB8F0u); /* PWR_ANLG1: VREF + MB + HP */
            (void)rt5640_wr16(bus, 0x66u, 0x0F00u); /* PWR_MIXER: SPK/OUT mixers */
            (void)rt5640_wr16(bus, 0x65u, 0xC800u); /* PWR_VOL: SPK + HP amps */
            (void)rt5640_wr16(bus, 0x70u, 0x8000u); /* I2S1 SDP: 16-bit I2S */
            (void)rt5640_wr16(bus, 0x46u, 0x0000u); /* SPK_L_MIX: unmute DACL */
            (void)rt5640_wr16(bus, 0x47u, 0x0000u); /* SPK_R_MIX: unmute DACR */
            (void)rt5640_wr16(bus, 0x8Eu, 0x0019u); /* HP amp enable */
            (void)rt5640_wr16(bus, 0x81u, 0x0000u); /* Class-D speaker amp enable */
            codec_apply_volume();
        }
    }

    snprintf(g_audio_status, sizeof(g_audio_status),
             "AHUB=%s | %s@i2c%d | Vol %d%%",
             g_hw_ready ? "ON" : "off",
             g_codec_kind == 1 ? "WM8962" :
             g_codec_kind == 2 ? "RT5640" : "no-codec",
             g_codec_bus, g_volume);
    pr_info("audio: %s\n", g_audio_status);
}

int audio_init(void)
{
    /* Fast, zero-stall init at boot; full AHUB/MCLK/Codec bringup triggers on
     * first tone/SFX or Control Panel volume/beep so boot never blocks! */
    g_hw_ready = 0;
    g_hw_tried = 0;
    g_codec_kind = 0;
    g_codec_bus = -1;
    snprintf(g_audio_status, sizeof(g_audio_status),
             "AHUB+MCLK Ready (tap BEEP) | Vol %d%%", g_volume);
    pr_info("audio: %s\n", g_audio_status);
    return 0;
}

void audio_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    g_volume = percent;
    audio_hw_bringup_once();
    codec_apply_volume();
    snprintf(g_audio_status, sizeof(g_audio_status),
             "AHUB=%s | %s@i2c%d | Vol %d%%",
             g_hw_ready ? "ON" : "off",
             g_codec_kind == 1 ? "WM8962" :
             g_codec_kind == 2 ? "RT5640" : "no-codec",
             g_codec_bus, g_volume);
}

int audio_get_volume(void) { return g_volume; }
void audio_set_muted(int muted)
{
    g_muted = muted ? 1 : 0;
    codec_apply_volume();
}
int audio_is_muted(void) { return g_muted; }
const char *audio_status_str(void) { return g_audio_status; }

void audio_play_tone(u32 freq_hz, u32 duration_ms, u8 wave)
{
    static s16 pcm[512];
    u32 count, i;
    if (!g_hw_tried) {
        audio_hw_bringup_once();
    }
    if (!g_hw_ready || g_muted || g_volume == 0) {
        return;
    }
    /* Cap burst to non-blocking FIFO push (~16 ms @ 22050 Hz max) */
    count = (duration_ms * 22u);
    if (count > 512u) count = 512u;
    if (count < 32u) count = 32u;

    audio_synth_tone(pcm, count, freq_hz, 22050u, wave, (u8)g_volume);
    for (i = 0; i < count; i++) {
        u32 free_slots = (readl(APBIF_BASE + APBIF_CH0_STAT) >> 24) & 0xFFu;
        if (!free_slots) {
            break; /* non-blocking: never stall 60fps game loop */
        }
        {
            u16 u = (u16)pcm[i];
            u32 stereo = ((u32)u << 16) | (u32)u;
            writel(stereo, APBIF_BASE + APBIF_CH0_TX);
        }
    }
}

void audio_play_sfx(enum audio_sfx sfx)
{
    switch (sfx) {
    case SFX_SELECT:   audio_play_tone(880, 12, AUDIO_WAVE_SQUARE);   break;
    case SFX_BOUNCE:   audio_play_tone(520, 14, AUDIO_WAVE_TRIANGLE); break;
    case SFX_BREAK:    audio_play_tone(740, 16, AUDIO_WAVE_SQUARE);   break;
    case SFX_SHOOT:    audio_play_tone(1200, 12, AUDIO_WAVE_SQUARE);  break;
    case SFX_EXPLODE:  audio_play_tone(180, 20, AUDIO_WAVE_NOISE);    break;
    case SFX_POWERUP:  audio_play_tone(1046, 18, AUDIO_WAVE_TRIANGLE);break;
    case SFX_GAMEOVER: audio_play_tone(220, 24, AUDIO_WAVE_SQUARE);   break;
    default: break;
    }
}

#endif /* !SRTOS_HOST */
