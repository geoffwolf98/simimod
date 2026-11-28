/*
 * simimod - music player for the ClockworkPi PicoCalc (Pico 2 / 2 W)
 *
 * 0.0.1: bring-up.  Screen, keyboard, battery, the SD card's SIMIMOD
 * folder (folders, .MOD, .SID, .MID), and the audio path with test
 * tones.  Playback of the files comes next.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "zw.h"
#include "font.h"
#include "gfx.h"
#include "fat.h"
#include "blockdev.h"
#include "overlay.h"
#include "lcd.h"
#include "kbd.h"
#include "sd.h"
#include "audio.h"
#include "tone.h"

#define MUSIC_DIR  "SIMIMOD"
#define RATE       32000
#define MAX_ENTRIES 256

/* what the shared code expects from a platform */
zw_stats_t zw_stats;
int zw_cancel;
void (*zw_progress)(int stage, uint32_t done, uint32_t total);
void *zw_alloc(size_t n) { return malloc(n ? n : 1); }
void *zw_calloc(size_t n) { return calloc(1, n ? n : 1); }
void zw_free(void *p) { free(p); }
void *zw_realloc(void *p, size_t o, size_t n) { (void)o; return realloc(p, n ? n : 1); }
void zw_log(const char *fmt, ...) { (void)fmt; }
int plat_sector_read(uint32_t lba, void *buf, uint32_t count) { return sd_read(lba, buf, count); }

/* ------------------------------------------------------------------ */

enum { T_DIR, T_MOD, T_SID, T_MID };
typedef struct entry {
	char name[13];
	uint8_t type;
	uint32_t size;
} entry_t;

static uint8_t fb[SCREEN_STRIDE * SCREEN_H];
static fat_vol_t vol;
static int card_ok;
static char dir[96] = MUSIC_DIR;	/* folder shown, from the card root */
static entry_t ent[MAX_ENTRIES];
static int nent, sel, top;
static char status[128];
static int battery = -1;
static tone_t tone;
static int tone_mode;			/* 0 off, else the key that started it */

static const char *type_tag[] = { "DIR", "MOD", "SID", "MID" };

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static void txt(int x, int base, int f, const char *s, int colour)
{
	font_draw(fb, SCREEN_STRIDE, SCREEN_H, x, base, f, s, strlen(s), colour);
}

static void txt_right(int xr, int base, int f, const char *s, int colour)
{
	txt(xr - font_width(f, s, strlen(s)), base, f, s, colour);
}

/* ------------------------------------------------------------------ */
/* the folder list */

static int ext_type(const char *n)
{
	const char *d = strrchr(n, '.');
	if (!d)
		return -1;
	if (!strcasecmp(d, ".MOD"))
		return T_MOD;
	if (!strcasecmp(d, ".SID"))
		return T_SID;
	if (!strcasecmp(d, ".MID") || !strcasecmp(d, ".MIDI"))
		return T_MID;
	return -1;
}

static int list_cb(void *arg, const fat_file_t *f)
{
	int t;
	(void)arg;
	if (nent >= MAX_ENTRIES || f->name[0] == '.')
		return 0;
	if (f->attr & 0x08)		/* volume label */
		return 0;
	t = (f->attr & 0x10) ? T_DIR : ext_type(f->name);
	if (t < 0)
		return 0;
	strncpy(ent[nent].name, f->name, sizeof(ent[0].name) - 1);
	ent[nent].name[sizeof(ent[0].name) - 1] = 0;
	ent[nent].type = (uint8_t)t;
	ent[nent].size = f->size;
	nent++;
	return 0;
}

static int ent_cmp(const void *a, const void *b)
{
	const entry_t *x = a, *y = b;
	if ((x->type == T_DIR) != (y->type == T_DIR))
		return x->type == T_DIR ? -1 : 1;
	return strcasecmp(x->name, y->name);
}

static void load_dir(void)
{
	int r;
	nent = sel = top = 0;
	if (!card_ok)
		return;
	r = fat_list(&vol, dir, list_cb, NULL);
	if (r < 0)
		snprintf(status, sizeof(status), "No %s folder on the card", dir);
	qsort(ent, nent, sizeof(ent[0]), ent_cmp);
}

/* ------------------------------------------------------------------ */
/* drawing */

#define TOP_H   18
#define ROW_H   20
#define LIST_Y  (TOP_H + 4)
#define LIST_N  10			/* rows shown */
#define FOOT_Y  (LIST_Y + LIST_N * ROW_H + 4)

static void meter(int x, int y, int w, int level)
{
	int fill = (int)((int64_t)level * w / 32767);
	gfx_rect(fb, SCREEN_STRIDE, SCREEN_H, x, y, w, 8, BLACK);
	if (fill > 2)
		gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, x + 1, y + 1, fill - 2, 6, BLACK);
}

static void draw(void)
{
	char s[160];
	int i, y, l, r;

	memset(fb, 0, sizeof(fb));
	ov_clear();

	/* top bar: name, folder, battery */
	gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, 0, SCREEN_W, TOP_H, BLACK);
	txt(4, 13, FONT_SMALLL, "simimod " SM_VERSION, WHITE);
	snprintf(s, sizeof(s), "/%s", dir);
	txt(100, 13, FONT_SMALLL, s, WHITE);
	if (battery >= 0) {
		snprintf(s, sizeof(s), "%d%%%s", battery & 0x7f, (battery & 0x80) ? "+" : "");
		txt_right(SCREEN_W - 4, 13, FONT_SMALLL, s, WHITE);
	}

	/* the list */
	y = LIST_Y;
	if (!card_ok) {
		txt(8, y + 16, FONT_TEXTL, "No SD card (or not FAT32)", BLACK);
	} else if (!nent) {
		snprintf(s, sizeof(s), "Nothing to play in /%s", dir);
		txt(8, y + 16, FONT_TEXTL, s, BLACK);
		txt(8, y + 36, FONT_SMALLL, "Put .MOD, .SID or .MID files there (8.3 names).", BLACK);
	}
	for (i = 0; i < LIST_N && top + i < nent; ++i) {
		const entry_t *e = &ent[top + i];
		int ry = y + i * ROW_H, c = BLACK;
		if (top + i == sel) {
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, ry, SCREEN_W, ROW_H, BLACK);
			c = WHITE;
		}
		txt(8, ry + 15, FONT_SMALLL, type_tag[e->type], c);
		snprintf(s, sizeof(s), "%s%s", e->name, e->type == T_DIR ? "/" : "");
		txt(44, ry + 15, FONT_TEXTL, s, c);
		if (e->type != T_DIR) {
			snprintf(s, sizeof(s), "%lu KB", (unsigned long)((e->size + 1023) / 1024));
			txt_right(SCREEN_W - 8, ry + 15, FONT_SMALLL, s, c);
		}
	}
	if (nent > LIST_N) {	/* scroll position */
		int bh = LIST_N * ROW_H, th = bh * LIST_N / nent;
		int ty = LIST_Y + (bh - th) * top / (nent - LIST_N);
		gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, SCREEN_W - 3, ty, 2, th, BLACK);
	}

	/* audio state */
	y = FOOT_Y;
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, y, SCREEN_W, BLACK);
	audio_levels(&l, &r);
	snprintf(s, sizeof(s), "%lu Hz  vol %d/%d  core1 %d%%  clicks %lu", (unsigned long)audio_rate(),
		 audio_volume(), AUDIO_VOL_MAX, audio_load(), (unsigned long)audio_underruns());
	txt(4, y + 14, FONT_SMALLL, s, BLACK);
	txt(4, y + 30, FONT_SMALLL, "L", BLACK);
	meter(16, y + 22, 130, l);
	txt(160, y + 30, FONT_SMALLL, "R", BLACK);
	meter(172, y + 22, 130, r);
	txt(4, y + 46, FONT_SMALLL, status, BLACK);

	/* keys */
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Enter play  Esc up  +/- volume  Shift+M loader", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "Tones: 1 both  2 left  3 right  4 L440/R660  0 stop", BLACK);
	lcd_present(fb);
}

/* ------------------------------------------------------------------ */

static void loader_menu(void)
{
	audio_set_source(NULL, NULL);
	watchdog_hw->scratch[0] = 0xe98cc638u;	/* pelrun's uf2loader: open the menu */
	watchdog_hw->scratch[1] = 1;
	watchdog_reboot(0, 0, 10);
	for (;;)
		tight_loop_contents();
}

static void start_tone(int key)
{
	int amp = 16384;	/* -6 dB */
	audio_set_source(NULL, NULL);
	memset(&tone, 0, sizeof(tone));
	switch (key) {
	case '1': tone_set(&tone, audio_rate(), 1000, 1000, amp); strcpy(status, "Tone: 1 kHz, both"); break;
	case '2': tone_set(&tone, audio_rate(), 1000, 0, amp); strcpy(status, "Tone: 1 kHz, left only"); break;
	case '3': tone_set(&tone, audio_rate(), 0, 1000, amp); strcpy(status, "Tone: 1 kHz, right only"); break;
	case '4': tone_set(&tone, audio_rate(), 440, 660, amp); strcpy(status, "Tone: 440 Hz left, 660 Hz right"); break;
	default:
		tone_mode = 0;
		strcpy(status, "Stopped");
		return;
	}
	tone_mode = key;
	audio_set_source(tone_render, &tone);
}

static void enter(void)
{
	entry_t *e;
	if (!nent)
		return;
	e = &ent[sel];
	if (e->type == T_DIR) {
		size_t n = strlen(dir);
		if (n + 1 + strlen(e->name) < sizeof(dir)) {
			snprintf(dir + n, sizeof(dir) - n, "/%s", e->name);
			status[0] = 0;
			load_dir();
		}
		return;
	}
	snprintf(status, sizeof(status), "%s: %s playback is not in this build yet", e->name,
		 type_tag[e->type]);
}

static void up(void)
{
	char *p = strrchr(dir, '/');
	if (!p)
		return;		/* already at /SIMIMOD */
	{
		char was[13];
		int i;
		strncpy(was, p + 1, sizeof(was) - 1);
		was[sizeof(was) - 1] = 0;
		*p = 0;
		status[0] = 0;
		load_dir();
		for (i = 0; i < nent; ++i)	/* keep the folder we came from selected */
			if (!strcasecmp(ent[i].name, was)) {
				sel = i;
				break;
			}
	}
}

static void key(int code)
{
	switch (code) {
	case KC_UP: if (sel > 0) sel--; break;
	case KC_DOWN: if (sel < nent - 1) sel++; break;
	case KC_PGUP: sel = sel > LIST_N ? sel - LIST_N : 0; break;
	case KC_PGDN: sel = sel + LIST_N < nent ? sel + LIST_N : (nent ? nent - 1 : 0); break;
	case KC_HOME: sel = 0; break;
	case KC_END: sel = nent ? nent - 1 : 0; break;
	case KC_ENTER: enter(); break;
	case KC_ESC: case KC_BS: up(); break;
	case '+': case '=': audio_set_volume(audio_volume() + 1); break;
	case '-': case '_': audio_set_volume(audio_volume() - 1); break;
	case '0': case ' ': start_tone(0); break;
	case '1': case '2': case '3': case '4': start_tone(code); break;
	case 'M': loader_menu(); break;		/* Shift+M */
	}
	if (sel < top)
		top = sel;
	if (sel >= top + LIST_N)
		top = sel - LIST_N + 1;
}

int main(void)
{
	uint32_t last_draw = 0, last_batt = 0;

	lcd_init();
	kbd_init();
	audio_init(RATE);
	strcpy(status, "Starting...");
	draw();

	if (sd_init() == 0) {
		bd_init(16);
		if (fat_mount(&vol) == 0)
			card_ok = 1;
	}
	status[0] = 0;
	load_dir();
	battery = kbd_battery();
	last_batt = now_ms();
	draw();

	for (;;) {
		int code, state, dirty = 0;
		uint32_t t = now_ms();
		while (kbd_read(&code, &state)) {
			if (state == KS_PRESSED ||
			    (state == KS_HOLD && (code == KC_UP || code == KC_DOWN || code == '+' || code == '-'))) {
				key(code);
				dirty = 1;
			}
		}
		if (t - last_batt >= 30000) {
			last_batt = t;
			battery = kbd_battery();
			dirty = 1;
		}
		/* meters move while something plays */
		if (tone_mode && t - last_draw >= 100)
			dirty = 1;
		if (dirty) {
			draw();
			last_draw = t;
		}
		sleep_ms(10);
	}
}
