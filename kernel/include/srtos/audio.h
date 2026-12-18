/* SurfaceRT_OS - Tegra 4 AHUB/I2S + Wolfson WM8962 Audio & Arcade SFX */
#ifndef SRTOS_AUDIO_H
#define SRTOS_AUDIO_H

#include <srtos/types.h>

enum audio_wave {
    AUDIO_WAVE_SQUARE = 0,
    AUDIO_WAVE_TRIANGLE = 1,
    AUDIO_WAVE_NOISE = 2,
};

enum audio_sfx {
    SFX_SELECT = 1,
    SFX_BOUNCE,
    SFX_BREAK,
    SFX_SHOOT,
    SFX_EXPLODE,
    SFX_POWERUP,
    SFX_GAMEOVER,
};

/* Host-testable PCM tone/noise generator */
void audio_synth_tone(s16 *out, u32 samples, u32 freq_hz,
                      u32 sample_rate, u8 wave, u8 volume_pct);

int audio_init(void);
void audio_set_volume(int percent);
int audio_get_volume(void);
void audio_set_muted(int muted);
int audio_is_muted(void);
void audio_play_tone(u32 freq_hz, u32 duration_ms, u8 wave);
void audio_play_sfx(enum audio_sfx sfx);
const char *audio_status_str(void);

#endif /* SRTOS_AUDIO_H */
