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
#define TEGRA_CLK_I2S1    11
#define TEGRA_CLK_D_AUDIO 106  /* CLK_ENB_V bit 10: AHUB/APBIF clock domain */
#define TEGRA_CLK_APB2APE 107  /* CLK_ENB_V bit 11: APB-to-APE bridge */

static int g_hw_ready;
static int g_codec_bus = -1;
static int g_volume = 75;
static int g_muted;
static char g_audio_status[64] = "not probed";

static int wm8962_write(int bus, u16 reg, u16 val)
{
    u8 buf[4];
    buf[0] = (u8)(reg >> 8);
    buf[1] = (u8)(reg & 0xFFu);
    buf[2] = (u8)(val >> 8);
    buf[3] = (u8)(val & 0xFFu);
    return i2c_xfer_buf(bus, 0x1Au, buf, 4u, 0, 0);
}

int audio_init(void)
{
    int bus;
    g_hw_ready = 0;
    g_codec_bus = -1;

    /* Probe Wolfson WM8962BE audio codec (0x1A) across Surface 2 I2C buses */
    for (bus = 0; bus < 5; bus++) {
        if (i2c_probe(bus, 0x1Au) == 0) {
            g_codec_bus = bus;
            /* Unmute speaker/headphone & set 16-bit I2S slave mode (WM8962) */
            (void)wm8962_write(bus, 0x0007u, 0x0002u); /* Audio Interface: 16-bit I2S */
            (void)wm8962_write(bus, 0x0031u, 0x00C0u); /* Class D Speaker enable */
            break;
        }
    }

    /* On Tegra 4 (T114), accessing TEGRA_AHUB_BASE (0x70080000) without
     * D_AUDIO (106), APB2APE (107), AND I2S1 (11) ALL ungated and out of reset
     * causes a hard APB bus lockup. Only touch AHUB MMIO when all 3 are active. */
    if (tegra_dev_accessible(TEGRA_CLK_D_AUDIO) &&
        tegra_dev_accessible(TEGRA_CLK_APB2APE) &&
        tegra_dev_accessible(TEGRA_CLK_I2S1)) {
        writel(BIT(31) | BIT(6) | (3u << 4), APBIF_BASE + APBIF_CH0_CTRL);
        writel(readl(I2S1_BASE) | BIT(31), I2S1_BASE);
        g_hw_ready = 1;
    }

    snprintf(g_audio_status, sizeof(g_audio_status),
             "AHUB=%s | WM8962=%s | Vol %d%%",
             g_hw_ready ? "ON" : "standby",
             g_codec_bus >= 0 ? "i2c-ok" : "standby",
             g_volume);
    pr_info("audio: %s\n", g_audio_status);
    return g_hw_ready ? 0 : -1;
}

void audio_set_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    g_volume = percent;
}

int audio_get_volume(void) { return g_volume; }
void audio_set_muted(int muted) { g_muted = muted ? 1 : 0; }
int audio_is_muted(void) { return g_muted; }
const char *audio_status_str(void) { return g_audio_status; }

void audio_play_tone(u32 freq_hz, u32 duration_ms, u8 wave)
{
    static s16 pcm[512];
    u32 count, i;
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
