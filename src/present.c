/*
 * simimod (from PicoWikiGuide) - sending only the changed rows of the screen
 * Licence: 0BSD (see COPYING).
 */
#include "present.h"
#include "overlay.h"
#include "gfx.h"

/* a row's fingerprint (FNV-1a): kept instead of a copy of the screen,
 * which saves 25 KB of RAM (simimod) */
static uint32_t row_hash(const uint8_t *p)
{
	uint32_t h = 2166136261u;
	int i;
	for (i = 0; i < SCREEN_STRIDE; ++i)
		h = (h ^ p[i]) * 16777619u;
	return h;
}

void (*present_poll)(void);	/* called now and then while sending rows (Bluetooth) */

void present_rows(const uint8_t *fb, uint32_t *shown, int *valid, const uint8_t level[4],
		  void (*start)(int y0, int y1), void (*row)(const uint8_t *rgb), void (*end)(void))
{
	static uint8_t line[SCREEN_W * 3];
	int y0 = 0, y1, y;
	ov_begin();		/* colour pictures changed: their rows go again */
#define CHANGED(yy) (!*valid || ov_row_dirty(yy) || \
		     row_hash(fb + (yy) * SCREEN_STRIDE) != shown[yy])
	for (;;) {
		while (y0 < SCREEN_H && !CHANGED(y0))
			y0++;
		if (y0 >= SCREEN_H)
			break;
		y1 = y0;
		while (y1 + 1 < SCREEN_H && CHANGED(y1 + 1))
			y1++;
		start(y0, y1);
		for (y = y0; y <= y1; ++y) {
			ov_row_rgb(fb + y * SCREEN_STRIDE, y, level, line);
			row(line);
			if (present_poll && !(y & 31))
				present_poll();
		}
		end();
		for (y = y0; y <= y1; ++y)
			shown[y] = row_hash(fb + y * SCREEN_STRIDE);
		y0 = y1 + 1;
	}
#undef CHANGED
	*valid = 1;
	ov_presented();
}
