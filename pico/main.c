/*
 * simimod - music player for the ClockworkPi PicoCalc (Pico 2 / 2 W)
 *
 * The file list of the SD card's SIMIMOD folder (folders, .MOD, .SID,
 * .MID), .MOD playback with a now-playing screen, and test tones.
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
#include "modplay.h"

#define MUSIC_DIR  "SIMIMOD"
#define RATE       32000
#define MAX_ENTRIES 256
#define MAX_MOD    (400u * 1024u)	/* largest module loaded into RAM */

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

enum { S_LIST, S_PLAY };
static int screen = S_LIST;
static uint8_t *mod_data;		/* the module playing (heap) */
static int playing = -1;		/* entry playing, -1 none */
static int paused;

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

static void top_bar(void)
{
	char s[160];
	gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, 0, SCREEN_W, TOP_H, BLACK);
	txt(4, 13, FONT_SMALLL, "simimod " SM_VERSION, WHITE);
	snprintf(s, sizeof(s), "/%s", dir);
	txt(100, 13, FONT_SMALLL, s, WHITE);
	if (battery >= 0) {
		snprintf(s, sizeof(s), "%d%%%s", battery & 0x7f, (battery & 0x80) ? "+" : "");
		txt_right(SCREEN_W - 4, 13, FONT_SMALLL, s, WHITE);
	}
}

/* the audio figures, meters and status from y */
static void audio_panel(int y)
{
	char s[160];
	int l, r;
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
}

static void draw_play(void)
{
	char s[160];
	modplay_info_t mi;
	int y = TOP_H + 26, w;

	modplay_info(&mi);
	txt(8, y, FONT_TITLEL, mi.title[0] ? mi.title : ent[playing].name, BLACK);
	y += 22;
	snprintf(s, sizeof(s), "%s   MOD, %d channels", ent[playing].name, mi.channels);
	txt(8, y, FONT_SMALLL, s, BLACK);
	y += 34;
	snprintf(s, sizeof(s), "%lu:%02lu / %lu:%02lu", (unsigned long)(mi.played_ms / 60000),
		 (unsigned long)(mi.played_ms / 1000 % 60), (unsigned long)(mi.length_ms / 60000),
		 (unsigned long)(mi.length_ms / 1000 % 60));
	txt(8, y, FONT_TITLEL, s, BLACK);
	if (paused)
		txt_right(SCREEN_W - 8, y, FONT_TITLEL, "PAUSED", BLACK);
	y += 12;
	/* progress through the song */
	w = mi.length_ms ? (int)((uint64_t)(SCREEN_W - 16) * ZW_MIN(mi.played_ms, mi.length_ms) / mi.length_ms) : 0;
	gfx_rect(fb, SCREEN_STRIDE, SCREEN_H, 8, y, SCREEN_W - 16, 10, BLACK);
	if (w > 2)
		gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 9, y + 1, w - 2, 8, BLACK);
	y += 34;
	snprintf(s, sizeof(s), "Position %d of %d    Row %d", mi.seq_pos + 1, mi.seq_len, mi.row);
	txt(8, y, FONT_TEXTL, s, BLACK);
	y += 22;
	snprintf(s, sizeof(s), "Stereo blend %d%%  (S: hard / soft / mono)", modplay_blend());
	txt(8, y, FONT_SMALLL, s, BLACK);
	y += 18;
	txt(8, y, FONT_SMALLL, "At the end it goes on to the next file.", BLACK);

	audio_panel(FOOT_Y);
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Space pause  Left/Right position  Up/Down track", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "+/- volume  S stereo  Esc list (keeps playing)", BLACK);
}

static void draw(void)
{
	char s[160];
	int i, y;

	memset(fb, 0, sizeof(fb));
	ov_clear();
	top_bar();
	if (screen == S_PLAY && playing >= 0) {
		draw_play();
		lcd_present(fb);
		return;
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
		txt(8, ry + 15, FONT_SMALLL, top + i == playing ? (paused ? "||" : ">>") : type_tag[e->type], c);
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

	audio_panel(FOOT_Y);

	/* keys */
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Enter play  Esc up  P playing  +/- volume  Shift+M loader", BLACK);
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

/* stop whatever plays and free the module */
static void stop_all(void)
{
	audio_set_source(NULL, NULL);	/* returns once core 1 has let go */
	tone_mode = 0;
	paused = 0;
	playing = -1;
	free(mod_data);
	mod_data = NULL;
}

static void start_tone(int key)
{
	int amp = 16384;	/* -6 dB */
	stop_all();
	if (screen == S_PLAY)
		screen = S_LIST;
	memset(&tone, 0, sizeof(tone));
	switch (key) {
	case '1': tone_set(&tone, audio_rate(), 1000, 1000, amp); strcpy(status, "Tone: 1 kHz, both"); break;
	case '2': tone_set(&tone, audio_rate(), 1000, 0, amp); strcpy(status, "Tone: 1 kHz, left only"); break;
	case '3': tone_set(&tone, audio_rate(), 0, 1000, amp); strcpy(status, "Tone: 1 kHz, right only"); break;
	case '4': tone_set(&tone, audio_rate(), 440, 660, amp); strcpy(status, "Tone: 440 Hz left, 660 Hz right"); break;
	default:
		strcpy(status, "Stopped");
		return;
	}
	tone_mode = key;
	audio_set_source(tone_render, &tone);
}

/* load and play entry i (a .MOD); 0 ok */
static int play_entry(int i)
{
	entry_t *e = &ent[i];
	fat_file_t f;
	char path[128];
	int r;

	stop_all();
	if (e->type != T_MOD) {
		snprintf(status, sizeof(status), "%s: %s playback is not in this build yet", e->name,
			 type_tag[e->type]);
		return -1;
	}
	if (e->size > MAX_MOD) {
		snprintf(status, sizeof(status), "%s: too big (%lu KB, %u KB at most)", e->name,
			 (unsigned long)(e->size / 1024), MAX_MOD / 1024);
		return -1;
	}
	snprintf(status, sizeof(status), "Loading %s...", e->name);
	draw();
	snprintf(path, sizeof(path), "%s/%s", dir, e->name);
	memset(&f, 0, sizeof(f));
	if (fat_lookup(&vol, path, &f) < 0 || fat_build_extents(&vol, &f, NULL, NULL) < 0) {
		fat_close(&f);
		snprintf(status, sizeof(status), "%s: cannot open", e->name);
		return -1;
	}
	mod_data = malloc(f.size ? f.size : 1);
	if (!mod_data) {
		fat_close(&f);
		snprintf(status, sizeof(status), "%s: not enough memory", e->name);
		return -1;
	}
	r = fat_read(&vol, &f, 0, mod_data, f.size);
	fat_close(&f);
	if (r < 0) {
		stop_all();
		snprintf(status, sizeof(status), "%s: read error", e->name);
		return -1;
	}
	if (modplay_open(mod_data, f.size, audio_rate()) < 0) {
		stop_all();
		snprintf(status, sizeof(status), "%s: not a module micromod knows", e->name);
		return -1;
	}
	playing = i;
	status[0] = 0;
	audio_set_source(modplay_render, NULL);
	return 0;
}

/* the next (dir +1) or previous (-1) playable file after entry i;
 * -1 if there is none */
static int find_track(int i, int step)
{
	int k;
	for (k = i + step; k >= 0 && k < nent; k += step)
		if (ent[k].type == T_MOD)
			return k;
	return -1;
}

static void track(int step)
{
	int k;
	if (playing < 0)
		return;
	k = find_track(playing, step);
	if (k < 0)
		return;
	sel = k;
	if (play_entry(k) < 0)
		screen = S_LIST;
}

static void pause_toggle(void)
{
	if (playing < 0)
		return;
	paused = !paused;
	audio_set_source(paused ? NULL : modplay_render, NULL);
}

static void move_position(int step)
{
	modplay_info_t mi;
	if (playing < 0)
		return;
	modplay_info(&mi);
	audio_set_source(NULL, NULL);
	modplay_set_position(mi.seq_pos + step);
	if (!paused)
		audio_set_source(modplay_render, NULL);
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
			stop_all();	/* entries move: the list index would be wrong */
			snprintf(dir + n, sizeof(dir) - n, "/%s", e->name);
			status[0] = 0;
			load_dir();
		}
		return;
	}
	if (play_entry(sel) == 0)
		screen = S_PLAY;
}

static void up(void)
{
	char *p = strrchr(dir, '/');
	if (!p)
		return;		/* already at /SIMIMOD */
	{
		char was[13];
		int i;
		stop_all();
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

static void key_play(int code)
{
	switch (code) {
	case ' ': pause_toggle(); break;
	case KC_LEFT: move_position(-1); break;
	case KC_RIGHT: move_position(1); break;
	case KC_UP: track(-1); break;
	case KC_DOWN: track(1); break;
	case KC_ESC: case KC_BS: screen = S_LIST; break;
	case 's': case 'S': {
		int b = modplay_blend();
		modplay_set_blend(b == 0 ? 25 : b == 25 ? 50 : 0);
		break;
	}
	case '0': stop_all(); screen = S_LIST; strcpy(status, "Stopped"); break;
	}
}

static void key(int code)
{
	/* both screens */
	switch (code) {
	case '+': case '=': audio_set_volume(audio_volume() + 1); return;
	case '-': case '_': audio_set_volume(audio_volume() - 1); return;
	case 'M': loader_menu(); return;		/* Shift+M */
	}
	if (screen == S_PLAY) {
		key_play(code);
		return;
	}
	switch (code) {
	case KC_UP: if (sel > 0) sel--; break;
	case KC_DOWN: if (sel < nent - 1) sel++; break;
	case KC_PGUP: sel = sel > LIST_N ? sel - LIST_N : 0; break;
	case KC_PGDN: sel = sel + LIST_N < nent ? sel + LIST_N : (nent ? nent - 1 : 0); break;
	case KC_HOME: sel = 0; break;
	case KC_END: sel = nent ? nent - 1 : 0; break;
	case KC_ENTER: enter(); break;
	case KC_ESC: case KC_BS: up(); break;
	case 'p': case 'P': if (playing >= 0) screen = S_PLAY; break;
	case '0': case ' ': start_tone(0); break;
	case '1': case '2': case '3': case '4': start_tone(code); break;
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
		/* end of the song: on to the next one, or stop */
		if (playing >= 0 && !paused) {
			modplay_info_t mi;
			modplay_info(&mi);
			if (mi.ended) {
				int k = find_track(playing, 1);
				if (k < 0) {
					stop_all();
					screen = S_LIST;
					strcpy(status, "End of the folder");
				} else {
					sel = k;
					if (play_entry(k) < 0)
						screen = S_LIST;
				}
				if (sel < top)
					top = sel;
				if (sel >= top + LIST_N)
					top = sel - LIST_N + 1;
				dirty = 1;
			}
		}
		/* meters and time move while something plays */
		if ((tone_mode || (playing >= 0 && !paused)) && t - last_draw >= 100)
			dirty = 1;
		if (dirty) {
			draw();
			last_draw = t;
		}
		sleep_ms(10);
	}
}
