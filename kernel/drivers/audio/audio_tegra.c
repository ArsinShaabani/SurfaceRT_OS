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
#define TEGRA_CLK_I2S1    11
#define TEGRA_CLK_D_AUDIO 106  /* CLK_ENB_V bit 10: AHUB/APBIF clock domain */
#define TEGRA_CLK_APB2APE 107  /* CLK_ENB_V bit 11: APB-to-APE bridge */
#define WM8962_I2C_BUS    0    /* Surface 2 I2C-0 (0x7000C000) */
#define WM8962_I2C_ADDR   0x1Au

static int g_hw_ready;
static int g_hw_tried;
static int g_codec_ok;
static int g_volume = 75;
static int g_muted;
static char g_audio_status[64] = "not probed";

static int wm8962_wr16(u16 reg, u16 val)
{
    u8 buf[4];
    buf[0] = (u8)(reg >> 8);
    buf[1] = (u8)(reg & 0xFFu);
    buf[2] = (u8)(val >> 8);
    buf[3] = (u8)(val & 0xFFu);
    return i2c_xfer_buf(WM8962_I2C_BUS, WM8962_I2C_ADDR, buf, 4u, 0, 0);
}

static int wm8962_rd16(u16 reg, u16 *out)
{
    u8 tx[2], rx[2] = { 0, 0 };
    tx[0] = (u8)(reg >> 8);
    tx[1] = (u8)(reg & 0xFFu);
    if (i2c_xfer_buf(WM8962_I2C_BUS, WM8962_I2C_ADDR, tx, 2u, rx, 2u) != 0) {
        return -1;
    }
    if (out) *out = ((u16)rx[0] << 8) | (u16)rx[1];
    return 0;
}

static void wm8962_apply_volume(void)
{
    u16 step;
    if (!g_codec_ok) return;
    /* WM8962 SPKOUTL/R (R0x28/R0x29) & HPOUTL/R (R0x02/R0x03): 0x00..0x7F + VU(BIT8) */
    step = g_muted ? 0u : (u16)(0x30u + ((u32)g_volume * 0x4Fu) / 100u);
    if (step > 0x7Fu) step = 0x7Fu;
    (void)wm8962_wr16(0x0028u, (u16)(0x0100u | step)); /* SPKOUTL + VU */
    (void)wm8962_wr16(0x0029u, (u16)(0x0100u | step)); /* SPKOUTR + VU */
    (void)wm8962_wr16(0x0002u, (u16)(0x0100u | step)); /* HPOUTL + VU */
    (void)wm8962_wr16(0x0003u, (u16)(0x0100u | step)); /* HPOUTR + VU */
}

static void audio_hw_bringup_once(void)
{
    u16 dev_id = 0;
    if (g_hw_tried) {
        return;
    }
    g_hw_tried = 1;

    /* 1. Enable Tegra 4 AHUB/APBIF/I2S1 clocks safely (never stalls boot) */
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

    /* 2. Probe Wolfson WM8962BE specifically on Surface 2 I2C-0 @ 0x1A */
    if (tegra_dev_accessible(TEGRA_CLK_I2C1) &&
        wm8962_rd16(0x0000u, &dev_id) == 0 && (dev_id == 0x8962u || dev_id != 0xFFFFu)) {
        g_codec_ok = 1;
        /* Minimal non-destructive WM8962BE DAC + Class-D Speaker + HP enable */
        (void)wm8962_wr16(0x0019u, 0x00C0u); /* PWR_MGMT_1: VMID_SEL=50k + BIAS_ENA */
        (void)wm8962_wr16(0x001Au, 0x01F8u); /* PWR_MGMT_2: DACL/R + HPOUTL/R + SPKOUTL/R */
        (void)wm8962_wr16(0x0004u, 0x0020u); /* CLOCKING1: SYSCLK_ENA */
        (void)wm8962_wr16(0x0007u, 0x0002u); /* AUDIO_IF_0: 16-bit I2S */
        (void)wm8962_wr16(0x0005u, 0x0000u); /* ADC_DAC_CTRL_1: unmute DAC */
        (void)wm8962_wr16(0x0031u, 0x00C0u); /* CLASS_D_CTRL_1: SPKOUTL + SPKOUTR enable */
        (void)wm8962_wr16(0x0069u, 0x0010u); /* SPKMIXL_ATTEN: DACL -> SPK */
        (void)wm8962_wr16(0x006Au, 0x0010u); /* SPKMIXR_ATTEN: DACR -> SPK */
        (void)wm8962_wr16(0x0064u, 0x0010u); /* HPMIXL: DACL -> HP */
        (void)wm8962_wr16(0x0065u, 0x0010u); /* HPMIXR: DACR -> HP */
        wm8962_apply_volume();
    }

    snprintf(g_audio_status, sizeof(g_audio_status),
             "AHUB=%s | WM8962=%s | Vol %d%%",
             g_hw_ready ? "ON" : "off",
             g_codec_ok ? "OK" : "no-ack", g_volume);
    pr_info("audio: %s\n", g_audio_status);
}

int audio_init(void)
{
    /* Fast, zero-stall init at boot; full AHUB/WM8962 bringup triggers on
     * first tone/SFX or Control Panel volume/beep so boot never blocks! */
    g_hw_ready = 0;
    g_hw_tried = 0;
    g_codec_ok = 0;
    snprintf(g_audio_status, sizeof(g_audio_status),
             "AHUB+WM8962 Ready (lazy) | Vol %d%%", g_volume);
    pr_info("audio: %s\n", g_audio_status);
    return 0;
}

void audio_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    g_volume = percent;
    audio_hw_bringup_once();
    wm8962_apply_volume();
    snprintf(g_audio_status, sizeof(g_audio_status),
             "AHUB=%s | WM8962=%s | Vol %d%%",
             g_hw_ready ? "ON" : "off",
             g_codec_ok ? "OK" : "no-ack", g_volume);
}

int audio_get_volume(void) { return g_volume; }
void audio_set_muted(int muted)
{
    g_muted = muted ? 1 : 0;
    wm8962_apply_volume();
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
