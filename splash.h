/*
 * FreaxOS 2026 - baremetal/splash.h
 * Splash + primitives mode 13h partagées / splash + shared 13h primitives.
 *
 * FR : le splash et le bureau bare-metal dessinent tous deux dans le VGA
 *      320x200 8bpp @ 0xA0000. Ce header expose les primitives et la palette
 *      DAC commune (configurée par le splash).
 * EN : splash and bare-metal desktop both draw into VGA 320x200 8bpp
 *      @ 0xA0000. This header exposes the primitives and the shared DAC
 *      palette (set up by the splash).
 */
#ifndef FREAX_BAREMETAL_SPLASH_H
#define FREAX_BAREMETAL_SPLASH_H

#include "freax/types.h"

#define SPL_W 320
#define SPL_H 200

/* palette DAC partagée (indices configurés par le splash / DAC indices) */
enum {
    C_BG0, C_BG1, C_BG2, C_BG3, C_BAND, C_ACCENT, C_WHITE, C_DIM,
    C_BAR, C_BARHI, C_TUX, C_BELLY, C_ORANGE, C_KEY, N_SPL_COLORS
};

void splash_show(void);
/* garder le mode 13h après le splash (bureau) / keep mode 13h after splash */
void splash_set_stay_graphics(int stay);

/* primitives de dessin / drawing primitives (clipping inclus) */
void spl_px(int x, int y, int c);
void spl_hline(int x0, int x1, int y, int c);
void spl_rect(int x0, int y0, int x1, int y1, int c);
void spl_text(int x, int y, const char *s, int color, int scale);
int  spl_text_w(const char *s, int scale);

#endif /* FREAX_BAREMETAL_SPLASH_H */
