#ifndef GGCORE_H
#define GGCORE_H
#include <stdint.h>
/* Built-in Game Gear core (Z80 + VDP + PSG) with level-data-aware widescreen rendering. */
int  gg_load(const uint8_t *data, uint32_t size);
void gg_run_frame(void);
void gg_set_pad(uint8_t mask, int start);   /* mask: 1 up, 2 down, 4 left, 8 right, 16 button 1, 32 button 2 */
uint32_t *gg_fb(void);                      /* 256x192, bytes R,G,B,A */
void gg_set_wide(int on);
int  gg_sms_top(void);                      /* Master System: first screen line of the 256x144 band */
int  gg_is_sms(void);                      /* 1 = Master System ROM */
int  gg_wide_on(void);                      /* 1 while the current frame is a full 256x144 level frame */
int  gg_audio_read(int16_t *out, int max);  /* mono, 44100 Hz */
void gg_audio_clear(void);
int  gg_dump(const char *prefix);                /* debug: write ram/vram/vregs/cram/state files; returns 1 on success */

/* F1 menu (cheats, widescreen/vsync options, zone select). The game is paused while it is open. */
void gg_menu_toggle(void);
int  gg_menu_is_open(void);
void gg_menu_key(int k);                    /* 0 up, 1 down, 2 left, 3 right, 4 select */
int  gg_menu_vsync(void);                   /* 1 if the frontend should present with vsync */

#endif
