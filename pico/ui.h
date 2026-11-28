/*
 * simimod - what main.c shares with the other screens (the editor)
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_UI_H
#define SM_UI_H
#include <stdint.h>
#include "gfx.h"
#include "font.h"
#include "overlay.h"

#define MUSIC_DIR  "/SIMIMOD"
#define TOP_H   18
#define ROW_H   20
#define LIST_Y  (TOP_H + 4)
#define LIST_N  10			/* rows shown */
#define FOOT_Y  (LIST_Y + LIST_N * ROW_H + 4)
#define OFF_MS     (5u * 60000u)	/* nothing pressed for this long: switch off */
#define OFF_WARN_MS 30000u

extern uint8_t fb[];
extern char status[128];
extern char dir[256];
extern int card_ok;
extern uint32_t last_key_ms;

uint32_t now_ms(void);
void txt(int x, int base, int f, const char *s, int colour);
void txt_right(int xr, int base, int f, const char *s, int colour);
void txt_fit(int x, int base, int f, const char *s, int maxw, int colour);
void top_bar(void);
void audio_panel(int y);
void draw(void);
void drain_keys(void);
void stop_all(void);
void power_off(void);
void heap_free(uint32_t *total, uint32_t *largest);
void load_dir(void);
void settings_save(void);

#endif
