/*
 * SurfaceRT_OS - Global On-Screen Touch Keyboard (OSK)
 *
 * Reusable 4-row QWERTY / Symbol virtual keyboard that overlays the bottom
 * of the screen so any app (Code Editor, Wi-Fi Config, Shell) works without
 * a physical Type Cover.
 */
#ifndef SRTOS_OSK_H
#define SRTOS_OSK_H

#include <srtos/types.h>

/* Special virtual key return codes from osk_handle_touch() */
#define OSK_KEY_NONE   0
#define OSK_KEY_BKSP   8
#define OSK_KEY_ENTER  10
#define OSK_KEY_HIDE   27

struct osk_state {
    int visible;
    int shift;
    int symbols;
    int last_key_row;
    int last_key_col;
};

void osk_init(struct osk_state *st);
void osk_draw(const struct osk_state *st);
/* Returns ASCII char (>0), OSK_KEY_BKSP/ENTER/HIDE, or OSK_KEY_NONE */
int osk_handle_touch(struct osk_state *st, u16 x, u16 y, int pressed);
u32 osk_top_y(void);

#endif /* SRTOS_OSK_H */
