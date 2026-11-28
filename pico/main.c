/*
 * simimod - music player for the ClockworkPi PicoCalc (Pico 2 / 2 W)
 *
 * The file list of the SD card's SIMIMOD folder (folders, .MOD, .SID,
 * .MID, .S3M, .XM, .IT), playback with a now-playing screen, test tones.
 * Licence: 0BSD (see COPYING).
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "zw.h"
#include "font.h"
#include "gfx.h"
#include "ff.h"
#include "store.h"
#include "lencache.h"
#include "ftpd.h"
#include "ftp_net.h"
#include "midiplay.h"
#include "sfflash.h"
#include "ui.h"
#include "edit.h"
#include "overlay.h"
#include "lcd.h"
#include "kbd.h"
#include "sd.h"
#include "audio.h"
#include "tone.h"
#include "modplay.h"
#include "xmplay.h"
#include "xmstore.h"
#include "sidplay.h"
#include "md5.h"
#include "songlen.h"

#define MUSIC_DIR  "/SIMIMOD"
#define CFG_PATH   "/SIMIMOD/SIMIMOD.CFG"
#define RATE       32000
#define MAX_ENTRIES 256
#define MAX_MOD    (448u * 1024u)	/* largest module tried (RAM decides) */
#define MAX_SID    (0x7e + 65536u)
#define MAX_MID    (256u * 1024u)
#define FLASH_MOD_MIN (300u * 1024u)	/* modules bigger than this play from flash */
#define FTP_OFF_MS (10u * 60000u)	/* FTP mode: no key and no FTP activity this long */

/* what the shared code expects from a platform */
zw_stats_t zw_stats;
int zw_cancel;
void (*zw_progress)(int stage, uint32_t done, uint32_t total);
void *zw_alloc(size_t n) { return malloc(n ? n : 1); }
void *zw_calloc(size_t n) { return calloc(1, n ? n : 1); }
void zw_free(void *p) { free(p); }
void *zw_realloc(void *p, size_t o, size_t n) { (void)o; return realloc(p, n ? n : 1); }
void zw_log(const char *fmt, ...) { (void)fmt; }

/* ------------------------------------------------------------------ */

enum { T_DIR, T_MOD, T_SID, T_MID, T_XM };
typedef struct entry {
	char *name;		/* UTF-8, long name (heap) */
	uint8_t type;
	uint32_t size;
	uint32_t *len_ms;	/* SID: length of each subtune, from Songlengths (heap) */
	uint16_t nlen;
} entry_t;

#define QUIET_END_MS 5000	/* a SID silent this long has ended */

uint8_t fb[SCREEN_STRIDE * SCREEN_H];
static FATFS fs;
int card_ok;
char dir[256] = MUSIC_DIR;	/* folder shown */
static entry_t ent[MAX_ENTRIES];
static int nent, sel, top;
char status[128];
static int battery = -1;
static uint32_t last_battery_ms;
static int ctrl_down;		/* Ctrl held */
static tone_t tone;
static int tone_mode;			/* 0 off, else the key that started it */

enum { S_LIST, S_PLAY };
static int screen = S_LIST;
static uint8_t *file_data;		/* the file playing (heap) */
static int mod_in_flash;		/* the module playing is in flash */
static int play_type;			/* T_MOD, T_SID, T_MID or T_XM */
uint32_t last_key_ms;		/* for the idle switch-off */
static char font_note[64];		/* which SoundFont MIDI uses */
extern const uint8_t basicfont[];
extern const uint32_t basicfont_len;
/* sid_limit_s: a SID without a known length ends at this (0 never); see settings */
static char lens_note[48];		/* what the song length lookup found */
static int playing = -1;		/* entry playing, -1 none */
static int paused;

static const char *type_tag[] = { "DIR", "MOD", "SID", "MID", "XM" };

/* the list's tag: S3M, XM and IT share a type */
static const char *tag_of(const entry_t *e)
{
	if (e->type == T_XM) {
		const char *d = strrchr(e->name, '.');
		return d && !strcasecmp(d, ".IT") ? "IT" : d && !strcasecmp(d, ".S3M") ? "S3M" : "XM";
	}
	return type_tag[e->type];
}

static int playable(int t) { return t == T_MOD || t == T_SID || t == T_MID || t == T_XM; }

/* free heap: total and (roughly) the largest block, by trying */
#include <malloc.h>
void heap_free(uint32_t *total, uint32_t *largest)
{
	extern char __StackLimit, end;
	struct mallinfo mi = mallinfo();
	uint32_t lo = 0, hi = (uint32_t)(&__StackLimit - &end);
	*total = hi - (uint32_t)mi.uordblks;
	while (hi - lo > 1024) {	/* binary search for the biggest malloc that works */
		uint32_t mid = (lo + hi) / 2;
		void *p = malloc(mid);
		if (p) {
			free(p);
			lo = mid;
		} else {
			hi = mid;
		}
	}
	*largest = lo;
}

uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

void txt(int x, int base, int f, const char *s, int colour)
{
	font_draw(fb, SCREEN_STRIDE, SCREEN_H, x, base, f, s, strlen(s), colour);
}

void txt_right(int xr, int base, int f, const char *s, int colour)
{
	txt(xr - font_width(f, s, strlen(s)), base, f, s, colour);
}

/* text cut to fit maxw pixels, ending "..." if cut (on a UTF-8 character
 * boundary) */
void txt_fit(int x, int base, int f, const char *s, int maxw, int colour)
{
	char b[300];
	size_t n = strlen(s);
	if (font_width(f, s, n) <= maxw) {
		txt(x, base, f, s, colour);
		return;
	}
	if (n > sizeof(b) - 4)
		n = sizeof(b) - 4;
	while (n > 0) {
		do
			--n;
		while (n > 0 && ((unsigned char)s[n] & 0xc0) == 0x80);
		memcpy(b, s, n);
		strcpy(b + n, "...");
		if (font_width(f, b, n + 3) <= maxw)
			break;
	}
	txt(x, base, f, b, colour);
}

/* ---- settings, kept in /SIMIMOD/SIMIMOD.CFG ---- */

static int sid_limit_s = 600;	/* a SID without a known length ends at this (0 never) */
static char cfg_font[128];	/* soundfont=NAME (in /SIMIMOD); empty: the first .sf2 there */
static int font_chosen;		/* the MIDI font has been looked for this session */
static uint32_t settings_changed;	/* when, 0 if saved */

static void settings_load(void)
{
	uint8_t b[256];
	uint32_t n;
	char *p;
	if (store_read_into(CFG_PATH, b, sizeof(b) - 1, &n) != ZW_OK)
		return;
	b[n] = 0;
	for (p = (char *)b; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
		int v;
		if (sscanf(p, "volume=%d", &v) == 1)
			audio_set_volume(v);
		else if (sscanf(p, "sid_limit=%d", &v) == 1 && (v == 0 || v == 300 || v == 600 || v == 1200))
			sid_limit_s = v;
		else if (sscanf(p, "mod_blend=%d", &v) == 1) {
			modplay_set_blend(v);
			xmplay_set_blend(v);
		}
		else if (!strncmp(p, "soundfont=", 10)) {
			size_t k = 0;
			p += 10;
			while (p[k] && p[k] != '\n' && p[k] != '\r' && k < sizeof(cfg_font) - 1) {
				cfg_font[k] = p[k];
				k++;
			}
			cfg_font[k] = 0;
		}
	}
}

void settings_save(void)
{
	char b[256];
	int n = snprintf(b, sizeof(b), "volume=%d\nsid_limit=%d\nmod_blend=%d\n%s%s%s", audio_volume(), sid_limit_s,
			 modplay_blend(), cfg_font[0] ? "soundfont=" : "", cfg_font, cfg_font[0] ? "\n" : "");
	store_write(CFG_PATH, b, (uint32_t)n);
	settings_changed = 0;
}

static void settings_touch(void)
{
	settings_changed = now_ms() | 1;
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
	if (!strcasecmp(d, ".XM") || !strcasecmp(d, ".IT") || !strcasecmp(d, ".S3M"))
		return T_XM;
	return -1;
}

static void add_entry(const FILINFO *fi)
{
	int t;
	if (nent >= MAX_ENTRIES || fi->fname[0] == '.' || (fi->fattrib & (AM_HID | AM_SYS)))
		return;
	t = (fi->fattrib & AM_DIR) ? T_DIR : ext_type(fi->fname);
	if (t < 0)
		return;
	memset(&ent[nent], 0, sizeof(ent[0]));
	ent[nent].name = strdup(fi->fname);
	if (!ent[nent].name)
		return;
	ent[nent].type = (uint8_t)t;
	ent[nent].size = (uint32_t)fi->fsize;
	nent++;
}

static int ent_cmp(const void *a, const void *b)
{
	const entry_t *x = a, *y = b;
	if ((x->type == T_DIR) != (y->type == T_DIR))
		return x->type == T_DIR ? -1 : 1;
	return strcasecmp(x->name, y->name);
}

static void find_lengths(void);

void load_dir(void)
{
	static DIR d;		/* static: keep the 4 KB stack free */
	static FILINFO fi;
	int i;
	for (i = 0; i < nent; ++i) {
		free(ent[i].len_ms);
		free(ent[i].name);
	}
	memset(ent, 0, sizeof(ent));
	nent = sel = top = 0;
	if (!card_ok)
		return;
	if (f_opendir(&d, dir) != FR_OK) {
		snprintf(status, sizeof(status), "No %s folder on the card", dir);
		return;
	}
	while (f_readdir(&d, &fi) == FR_OK && fi.fname[0])
		add_entry(&fi);
	f_closedir(&d);
	qsort(ent, nent, sizeof(ent[0]), ent_cmp);
	find_lengths();
}

/* ------------------------------------------------------------------ */
/* drawing */


static void meter(int x, int y, int w, int level)
{
	int fill = (int)((int64_t)level * w / 32767);
	gfx_rect(fb, SCREEN_STRIDE, SCREEN_H, x, y, w, 8, BLACK);
	if (fill > 2)
		gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, x + 1, y + 1, fill - 2, 6, BLACK);
}

void top_bar(void)
{
	char s[160];
	gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, 0, SCREEN_W, TOP_H, BLACK);
	txt(4, 13, FONT_SMALLL, "simimod " SM_VERSION, WHITE);
	snprintf(s, sizeof(s), "/%s", dir);
	txt_fit(100, 13, FONT_SMALLL, s, SCREEN_W - 150, WHITE);
	if (battery >= 0) {
		snprintf(s, sizeof(s), "%d%%%s", battery & 0x7f, (battery & 0x80) ? "+" : "");
		txt_right(SCREEN_W - 4, 13, FONT_SMALLL, s, WHITE);
	}
}

/* the audio figures, meters and status from y */
void audio_panel(int y)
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
	txt(4, y + 46, FONT_SMALLL, status[0] || screen != S_LIST ? status : lens_note, BLACK);
}

static void time_line(int y, uint32_t ms, uint32_t len_ms, int show_len)
{
	char s[64];
	if (show_len)
		snprintf(s, sizeof(s), "%lu:%02lu / %lu:%02lu", (unsigned long)(ms / 60000), (unsigned long)(ms / 1000 % 60),
			 (unsigned long)(len_ms / 60000), (unsigned long)(len_ms / 1000 % 60));
	else
		snprintf(s, sizeof(s), "%lu:%02lu", (unsigned long)(ms / 60000), (unsigned long)(ms / 1000 % 60));
	txt(8, y, FONT_TITLEL, s, BLACK);
	if (paused)
		txt_right(SCREEN_W - 8, y, FONT_TITLEL, "PAUSED", BLACK);
	if (show_len) {	/* progress */
		int w = len_ms ? (int)((uint64_t)(SCREEN_W - 16) * ZW_MIN(ms, len_ms) / len_ms) : 0;
		gfx_rect(fb, SCREEN_STRIDE, SCREEN_H, 8, y + 12, SCREEN_W - 16, 10, BLACK);
		if (w > 2)
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 9, y + 13, w - 2, 8, BLACK);
	}
}

static void draw_play_mod(void)
{
	char s[160];
	modplay_info_t mi;
	int y = TOP_H + 26;

	modplay_info(&mi);
	txt_fit(8, y, FONT_TITLEL, mi.title[0] ? mi.title : ent[playing].name, SCREEN_W - 16, BLACK);
	y += 22;
	snprintf(s, sizeof(s), "MOD, %d channels%s   %s", mi.channels, mod_in_flash ? ", from flash" : "",
		 ent[playing].name);
	txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
	y += 34;
	time_line(y, mi.played_ms, mi.length_ms, 1);
	y += 46;
	snprintf(s, sizeof(s), "Position %d of %d    Row %d", mi.seq_pos + 1, mi.seq_len, mi.row);
	txt(8, y, FONT_TEXTL, s, BLACK);
	y += 22;
	snprintf(s, sizeof(s), "Stereo blend %d%%  (S: hard / soft / mono)", modplay_blend());
	txt(8, y, FONT_SMALLL, s, BLACK);
	y += 18;
	txt(8, y, FONT_SMALLL, "At the end it goes on to the next file.", BLACK);

	audio_panel(FOOT_Y);
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Space pause  Left/Right position  Up/Down file", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "+/- volume  S stereo  Esc list (keeps playing)", BLACK);
}

static void draw_play_xm(void)
{
	char s[160];
	xmplay_info_t xi;
	int y = TOP_H + 26;

	xmplay_info(&xi);
	txt_fit(8, y, FONT_TITLEL, xi.title[0] ? xi.title : ent[playing].name, SCREEN_W - 16, BLACK);
	y += 22;
	snprintf(s, sizeof(s), "%s, %d channels%s   %s", tag_of(&ent[playing]), xi.channels,
		 mod_in_flash ? ", samples in flash" : "", ent[playing].name);
	txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
	y += 16;
	txt_fit(8, y, FONT_SMALLL, xi.format, SCREEN_W - 16, BLACK);
	y += 18;
	time_line(y, xi.played_ms, xi.length_ms, 1);
	y += 46;
	snprintf(s, sizeof(s), "Position %d of %d    Row %d", xi.seq_pos + 1, xi.seq_len, xi.row);
	txt(8, y, FONT_TEXTL, s, BLACK);
	y += 22;
	snprintf(s, sizeof(s), "Voices %d    Stereo blend %d%%  (S)", xi.voices, modplay_blend());
	txt(8, y, FONT_SMALLL, s, BLACK);
	y += 18;
	txt(8, y, FONT_SMALLL, "At the end it goes on to the next file.", BLACK);

	audio_panel(FOOT_Y);
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Space pause  Left/Right position  Up/Down file", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "+/- volume  S stereo  Esc list (keeps playing)", BLACK);
}

/* the playing SID tune's length from Songlengths, or 0 */
static uint32_t sid_known_len(int subtune)
{
	if (playing < 0 || play_type != T_SID || subtune < 1 || subtune > ent[playing].nlen)
		return 0;
	return ent[playing].len_ms[subtune - 1];
}

static void draw_play_sid(void)
{
	char s[160];
	sidplay_info_t si;
	uint32_t len;
	int y = TOP_H + 26;

	sidplay_info(&si);
	len = sid_known_len(si.subtune);
	txt_fit(8, y, FONT_TITLEL, si.title[0] ? si.title : ent[playing].name, SCREEN_W - 16, BLACK);
	y += 20;
	txt(8, y, FONT_TEXTL, si.author, BLACK);
	y += 16;
	snprintf(s, sizeof(s), "%s   %s", si.released, ent[playing].name);
	txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
	y += 30;
	time_line(y, si.played_ms, len, len > 0);
	y += 46;
	snprintf(s, sizeof(s), "Tune %d of %d    %s%s%s", si.subtune, si.subtunes,
		 si.chips > 1 ? (si.chips == 2 ? "2 x " : "3 x ") : "", si.model == 8580 ? "8580" : "6581",
		 si.rsid ? "   RSID" : "");
	txt(8, y, FONT_TEXTL, s, BLACK);
	y += 22;
	if (len)
		snprintf(s, sizeof(s), "Length from Songlengths.md5");
	else if (sid_limit_s)
		snprintf(s, sizeof(s), "Ends after 5 s of silence, or at %d:00 (L)", sid_limit_s / 60);
	else
		snprintf(s, sizeof(s), "Ends after 5 s of silence, or never (L)");
	txt(8, y, FONT_SMALLL, s, BLACK);
	if (si.rsid) {
		y += 18;
		txt(8, y, FONT_SMALLL, "RSID tunes need a fuller C64: some will not play.", BLACK);
	}

	audio_panel(FOOT_Y);
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Space pause  Left/Right 10 s  , . tune  Up/Down file", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "+/- volume  L limit  Esc list (keeps playing)", BLACK);
}

static void draw_play_mid(void)
{
	char s[160];
	midiplay_info_t mi;
	int y = TOP_H + 26, c;

	midiplay_info(&mi);
	txt_fit(8, y, FONT_TITLEL, mi.title[0] ? mi.title : ent[playing].name, SCREEN_W - 16, BLACK);
	y += 20;
	snprintf(s, sizeof(s), "MIDI   %s", ent[playing].name);
	txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
	y += 30;
	time_line(y, mi.played_ms, mi.length_ms, 1);
	y += 34;
	/* the 16 channels */
	for (c = 0; c < 16; ++c) {
		int x = 8 + c * 19, h = mi.level[c] * 36 / 127;
		gfx_rect(fb, SCREEN_STRIDE, SCREEN_H, x, y, 15, 38, BLACK);
		if (h > 1)
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, x + 1, y + 37 - h, 13, h, BLACK);
		snprintf(s, sizeof(s), "%d", c + 1);
		txt(x + (c < 9 ? 4 : 1), y + 50, FONT_SMALLL, s, BLACK);
	}
	y += 68;
	snprintf(s, sizeof(s), "Voices %d   SoundFont: %s", mi.voices, font_note);
	txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);

	audio_panel(FOOT_Y);
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Space pause  Left/Right 10 s  Up/Down file", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "+/- volume  Esc list (keeps playing)", BLACK);
}

static void draw_play(void)
{
	if (play_type == T_SID)
		draw_play_sid();
	else if (play_type == T_MID)
		draw_play_mid();
	else if (play_type == T_XM)
		draw_play_xm();
	else
		draw_play_mod();
}

void draw(void)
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
		txt(8, y + 36, FONT_SMALLL, "Put .MOD .S3M .XM .IT .SID or .MID files there.", BLACK);
	}
	for (i = 0; i < LIST_N && top + i < nent; ++i) {
		const entry_t *e = &ent[top + i];
		int ry = y + i * ROW_H, c = BLACK;
		if (top + i == sel) {
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, ry, SCREEN_W, ROW_H, BLACK);
			c = WHITE;
		}
		txt(8, ry + 15, FONT_SMALLL, top + i == playing ? (paused ? "||" : ">>") : tag_of(e), c);
		snprintf(s, sizeof(s), "%s%s", e->name, e->type == T_DIR ? "/" : "");
		txt_fit(44, ry + 15, FONT_TEXTL, s, SCREEN_W - 44 - (e->type == T_DIR ? 8 : 60), c);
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
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Enter play  E edit  Ctrl+N new  C check  Shift+F/R/O/M", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "Tones: 1 both  2 left  3 right  4 L440/R660  0 stop", BLACK);
	lcd_present(fb);
}

/* ------------------------------------------------------------------ */


/* before a reboot or power off: stop, and save settings not yet saved */
static void shut_down(const char *msg)
{
	stop_all();
	if (settings_changed && card_ok)
		settings_save();
	strcpy(status, msg);
	draw();
}

/* Shift+R: start simimod again */
static void restart(void)
{
	shut_down("Restarting...");
	watchdog_hw->scratch[0] = 0;	/* not the loader's menu: straight back into simimod */
	watchdog_reboot(0, 0, 10);
	for (;;)
		tight_loop_contents();
}

/* Shift+O: switch off (the keyboard's power chip cuts the power) */
void power_off(void)
{
	uint32_t t0;
	int code, state;
	shut_down("Switching off...");
	kbd_power_off(6);
	t0 = now_ms();
	while (now_ms() - t0 < 12000)	/* power goes in about 6 s */
		sleep_ms(100);
	/* still here: the keyboard firmware cannot switch off */
	strcpy(status, "This keyboard cannot switch off: press a key");
	draw();
	drain_keys();
	for (;;) {
		if (kbd_read(&code, &state) && state == KS_PRESSED)
			break;
		sleep_ms(50);
	}
	status[0] = 0;
}

/* ---- FTP mode (Shift+F; Esc ends it) ---- */

#define FTP_CONF "/config_ftp.conf"	/* the same file as PicoCalc_FTP */
static int ftp_off_in;			/* seconds to the idle switch-off, 0 if not near */

/* "key=value" from the config text; 0 if found */
static int conf_get(const char *text, const char *key, char *out, size_t outlen)
{
	size_t kl = strlen(key);
	const char *p = text;
	while (p && *p) {
		const char *e = strchr(p, '\n'), *end = e ? e : p + strlen(p);
		while (*p == ' ' || *p == '\t')
			++p;
		if (!strncmp(p, key, kl) && p[kl] == '=') {
			const char *v = p + kl + 1;
			size_t n = (size_t)(end - v);
			while (n && (v[n - 1] == '\r' || v[n - 1] == ' ' || v[n - 1] == '\t'))
				n--;
			if (n >= outlen)
				n = outlen - 1;
			memcpy(out, v, n);
			out[n] = 0;
			return 0;
		}
		p = e ? e + 1 : NULL;
	}
	return -1;
}

static void draw_ftp(int net, const char *ssid, const char *user, const char *pass)
{
	char s[160];
	const ftpd_stat_t *st = ftpd_status();
	int y = TOP_H + 30;
	memset(fb, 0, sizeof(fb));
	ov_clear();
	top_bar();
	txt(8, y, FONT_TITLEL, "FTP mode", BLACK);
	y += 30;
	if (net == FTPNET_CONNECTING) {
		snprintf(s, sizeof(s), "Joining %s...", ssid);
		txt_fit(8, y, FONT_TEXTL, s, SCREEN_W - 16, BLACK);
	} else if (net < 0) {
		const char *why = net == FTPNET_ERR_AUTH ? "wrong Wi-Fi password" :
				  net == FTPNET_ERR_NONET ? "network not found" :
				  net == FTPNET_ERR_INIT ? "Wi-Fi chip did not start" :
				  net == FTPNET_ERR_LISTEN ? "cannot open port 21" : "could not join";
		snprintf(s, sizeof(s), "Wi-Fi: %s", why);
		txt_fit(8, y, FONT_TEXTL, s, SCREEN_W - 16, BLACK);
		y += 20;
		txt_fit(8, y, FONT_SMALLL, "Check " FTP_CONF " (ssid, password)", SCREEN_W - 16, BLACK);
	} else {
		snprintf(s, sizeof(s), "ftp://%s", ftpnet_ip());
		txt(8, y, FONT_TITLEL, s, BLACK);
		y += 22;
		snprintf(s, sizeof(s), "User %s   password %s", user, pass);
		txt_fit(8, y, FONT_TEXTL, s, SCREEN_W - 16, BLACK);
		y += 18;
		txt_fit(8, y, FONT_SMALLL, "Passive mode, port 21. The whole card is shared.", SCREEN_W - 16, BLACK);
		y += 30;
		snprintf(s, sizeof(s), "%s%s", st->connected ? (st->logged_in ? "Client logged in" : "Client connected")
							  : "No client", st->busy ? "   transferring" : "");
		txt_fit(8, y, FONT_TEXTL, s, SCREEN_W - 16, BLACK);
		y += 20;
		txt_fit(8, y, FONT_SMALLL, st->last, SCREEN_W - 16, BLACK);
		y += 18;
		snprintf(s, sizeof(s), "Received %lu files, %lu KB   sent %lu files, %lu KB", (unsigned long)st->files_in,
			 (unsigned long)(st->bytes_in / 1024), (unsigned long)st->files_out,
			 (unsigned long)(st->bytes_out / 1024));
		txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
	}
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 20, SCREEN_W, BLACK);
	if (ftp_off_in) {
		snprintf(s, sizeof(s), "Idle: switching off in %d s (press a key)", ftp_off_in);
		txt(4, SCREEN_H - 5, FONT_SMALLL, s, BLACK);
	} else {
		txt(4, SCREEN_H - 5, FONT_SMALLL, "Esc: stop FTP (Wi-Fi off)", BLACK);
	}
	lcd_present(fb);
}

static void ftp_mode(void)
{
	char conf[512], ssid[64], wpass[64], user[64], pass[64];
	uint32_t n, last = 0;
	int net, code, state, off_after = 0;
	uint32_t seen_activity = 0;

	if (!card_ok) {
		strcpy(status, "No SD card");
		return;
	}
	if (store_read_into(FTP_CONF, (uint8_t *)conf, sizeof(conf) - 1, &n) != ZW_OK) {
		strcpy(status, "FTP: no " FTP_CONF " at the top of the card");
		return;
	}
	conf[n] = 0;
	if (conf_get(conf, "ssid", ssid, sizeof(ssid)) || conf_get(conf, "password", wpass, sizeof(wpass)) ||
	    conf_get(conf, "ftp_user", user, sizeof(user)) || conf_get(conf, "ftp_password", pass, sizeof(pass))) {
		strcpy(status, "FTP: " FTP_CONF " needs ssid, password, ftp_user, ftp_password");
		return;
	}
	stop_all();
	if (settings_changed)
		settings_save();
	screen = S_LIST;
	ftpnet_start(ssid, wpass, user, pass);
	drain_keys();
	for (;;) {
		uint32_t t = now_ms();
		net = ftpnet_poll();
		while (kbd_read(&code, &state)) {
			last_key_ms = t;
			if (code == KC_ESC && state == KS_PRESSED)
				goto out;
		}
		/* idle: FTP commands and data count as use, a client just being
		 * connected does not; 10 minutes, then Wi-Fi off and switch off */
		if (ftpd_status()->activity != seen_activity) {
			seen_activity = ftpd_status()->activity;
			last_key_ms = t;
		}
		if ((int32_t)(t - last_key_ms) >= (int32_t)FTP_OFF_MS) {
			off_after = 1;
			goto out;
		}
		ftp_off_in = (int32_t)(t - last_key_ms) >= (int32_t)(FTP_OFF_MS - OFF_WARN_MS)
				     ? (int)((FTP_OFF_MS - (t - last_key_ms) + 999) / 1000) : 0;
		if (t - last >= 250) {
			last = t;
			draw_ftp(net, ssid, user, pass);
		}
		if (t - last_battery_ms >= 30000) {
			last_battery_ms = t;
			battery = kbd_battery();
		}
	}
out:
	strcpy(status, "Stopping FTP...");
	draw();
	ftpnet_stop();
	/* files may have come or gone */
	{
		static char was[256];
		int i;
		snprintf(was, sizeof(was), "%s", nent ? ent[sel].name : "");
		if (f_stat(dir, NULL) != FR_OK)
			strcpy(dir, MUSIC_DIR);
		load_dir();
		for (i = 0; i < nent; ++i)
			if (!strcmp(ent[i].name, was)) {
				sel = i;
				break;
			}
		if (sel >= top + LIST_N)
			top = sel - LIST_N + 1;
	}
	strcpy(status, "FTP stopped");
	font_chosen = 0;	/* a new SoundFont may have come */
	last_key_ms = now_ms();
	if (off_after)
		power_off();
}

static void loader_menu(void)
{
	shut_down("To the loader...");
	watchdog_hw->scratch[0] = 0xe98cc638u;	/* pelrun's uf2loader: open the menu */
	watchdog_hw->scratch[1] = 1;
	watchdog_reboot(0, 0, 10);
	for (;;)
		tight_loop_contents();
}

/* stop whatever plays and free the module */
void stop_all(void)
{
	audio_set_source(NULL, NULL);	/* returns once core 1 has let go */
	tone_mode = 0;
	paused = 0;
	playing = -1;
	sidplay_close();
	midiplay_close();
	xmplay_close();
	free(file_data);
	file_data = NULL;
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

static audio_source_t play_source(void)
{
	return play_type == T_SID ? sidplay_render : play_type == T_MID ? midiplay_render :
	       play_type == T_XM ? xmplay_render : modplay_render;
}

/* ---- the SoundFont for MIDI ---- */

static const uint8_t *font_data;
static uint32_t font_len;

static const char *copy_what = "the SoundFont";

static int font_progress(uint32_t done, uint32_t total)
{
	static uint32_t last;
	int k, st, stop = 0;
	uint32_t t = now_ms();
	while (kbd_read(&k, &st))
		if (k == KC_ESC && st == KS_PRESSED)
			stop = 1;
	if (t - last >= 300 || done == total) {
		last = t;
		snprintf(status, sizeof(status), "Copying %s into flash... %lu%%  (Esc stops)", copy_what,
			 (unsigned long)((uint64_t)done * 100 / (total ? total : 1)));
		draw();
	}
	return stop;
}

/* the font: soundfont= from SIMIMOD.CFG, or the first .sf2 in /SIMIMOD,
 * copied into flash once; else the built-in one */
static const uint8_t *midi_font(uint32_t *len)
{
	static DIR d;
	static FILINFO fi;
	static char name[256], path[300];
	uint32_t date, max = sfflash_max();
	if (font_chosen) {
		*len = font_len;
		return font_data;
	}
	font_chosen = 1;
	font_data = basicfont;
	font_len = basicfont_len;
	strcpy(font_note, "built-in (put a .sf2 in SIMIMOD)");
	name[0] = 0;
	if (cfg_font[0]) {
		snprintf(name, sizeof(name), "%s", cfg_font);
	} else if (f_opendir(&d, MUSIC_DIR) == FR_OK) {
		while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
			const char *dot = strrchr(fi.fname, '.');
			if (!(fi.fattrib & AM_DIR) && dot && !strcasecmp(dot, ".sf2") &&
			    (!name[0] || strcasecmp(fi.fname, name) < 0))
				snprintf(name, sizeof(name), "%s", fi.fname);
		}
		f_closedir(&d);
	}
	if (!name[0]) {
		*len = font_len;
		return font_data;
	}
	snprintf(path, sizeof(path), "%s/%s", MUSIC_DIR, name);
	if (f_stat(path, &fi) != FR_OK) {
		snprintf(font_note, sizeof(font_note), "built-in (%s not found)", name);
	} else if (!max || fi.fsize > max) {
		snprintf(font_note, sizeof(font_note), "built-in (%s: %lu KB, %lu KB fit)", name,
			 (unsigned long)(fi.fsize / 1024), (unsigned long)(max / 1024));
	} else {
		const uint8_t *p;
		uint32_t l;
		date = (uint32_t)fi.fdate << 16 | fi.ftime;
		p = sfflash_find(name, (uint32_t)fi.fsize, date, &l);
		if (!p) {
			copy_what = "the SoundFont";
			p = sfflash_copy(path, name, (uint32_t)fi.fsize, date, font_progress, &l);
			drain_keys();
			status[0] = 0;
		}
		if (p) {
			font_data = p;
			font_len = l;
			snprintf(font_note, sizeof(font_note), "%s", name);
		} else {
			snprintf(font_note, sizeof(font_note), "built-in (copying %s stopped)", name);
			font_chosen = 0;	/* try again next time */
		}
	}
	*len = font_len;
	return font_data;
}

/* a big module in the flash's module area: there already, or copied */
static const uint8_t *mod_flash(const char *path, const entry_t *e, uint32_t *len)
{
	static FILINFO fi;
	const uint8_t *p;
	uint32_t date;
	if (f_stat(path, &fi) != FR_OK)
		return NULL;
	date = (uint32_t)fi.fdate << 16 | fi.ftime;
	p = flashslot_find(FLASH_MODULE, path, (uint32_t)fi.fsize, date, len);
	if (!p) {
		static char what[80];
		snprintf(what, sizeof(what), "%s", e->name);
		copy_what = what;
		p = flashslot_copy(FLASH_MODULE, path, path, (uint32_t)fi.fsize, date, font_progress, len);
		drain_keys();
	}
	return p;
}

/* ---- S3M, XM and IT through libxmp ----
 * The file is read from the card as libxmp asks (not into RAM), and its
 * samples go into the flash's module area as they are made (xmstore):
 * only the patterns and instruments take RAM.  The second time the
 * same module loads, the samples are found there and nothing is written.
 *
 * libxmp's loaders need about 2.5 KB more stack than the 4 KB main stack
 * can spare (it is all of SCRATCH_Y), so the load runs on a 12 KB block
 * from the heap, given back afterwards.  MSPLIM is cleared meanwhile in
 * case anything set it. */
#define XM_STACK (12u * 1024u)

extern void *(*libxmp_sample_store)(const void *, int);
extern int (*libxmp_sample_owns)(const void *);
extern void *(*libxmp_stream_open)(int len);
extern int (*libxmp_stream_write)(const void *p, int len);
extern int (*libxmp_stream_close)(void);

static FIL xm_fil;
static uint32_t xm_size;
static int xo_result;

static unsigned long xm_read(void *dest, unsigned long size, unsigned long n, void *priv)
{
	UINT got = 0;
	(void)priv;
	if (!size || !n)
		return 0;
	if (f_read(&xm_fil, dest, (UINT)(size * n), &got) != FR_OK)
		return 0;
	return got / size;
}

static int xm_seek(void *priv, long off, int whence)
{
	FSIZE_t to = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? f_tell(&xm_fil) : f_size(&xm_fil);
	(void)priv;
	if (off < 0 && (FSIZE_t)(-off) > to)
		return -1;
	return f_lseek(&xm_fil, to + off) == FR_OK ? 0 : -1;
}

static long xm_tell(void *priv)
{
	(void)priv;
	return (long)f_tell(&xm_fil);
}

static int xm_erase(uint32_t off) { return flashslot_erase_sector(FLASH_MODULE, off); }
static int xm_program(uint32_t off, const uint8_t *d) { return flashslot_program_sector(FLASH_MODULE, off, d); }

static int xm_progress(uint32_t done, int writing)
{
	static uint32_t last;
	int k, st, stop = 0;
	uint32_t t = now_ms();
	while (kbd_read(&k, &st))
		if (k == KC_ESC && st == KS_PRESSED)
			stop = 1;
	if (writing && t - last >= 300) {
		last = t;
		snprintf(status, sizeof(status), "Samples into flash: %lu KB (first time only; Esc stops)",
			 (unsigned long)(done / 1024));
		draw();
	}
	return stop;
}

static void xo_call(void)
{
	static const xmplay_io_t io = { xm_read, xm_seek, xm_tell };
	xo_result = xmplay_open_cb(&xm_fil, &io, audio_rate());	/* libxmp refuses a NULL handle */
}

static void __attribute__((noinline)) run_on_stack(void (*fn)(void), uint8_t *top)
{
	__asm volatile(
		"mrs r5, msplim\n"
		"movs r6, #0\n"
		"msr msplim, r6\n"
		"mov r4, sp\n"
		"mov sp, %1\n"
		"blx %0\n"
		"mov sp, r4\n"
		"msr msplim, r5\n"
		: : "r"(fn), "r"(top)
		: "r0", "r1", "r2", "r3", "r4", "r5", "r6", "r12", "lr", "memory", "cc");
}

/* load the module at path; 0 ok */
static int xm_open(const char *path)
{
	xms_dev_t d;
	uint8_t *st;
	int r;

	if (f_open(&xm_fil, path, FA_READ) != FR_OK)
		return ZW_ENOTFOUND;
	xm_size = (uint32_t)f_size(&xm_fil);
	malloc_trim(0);
	st = malloc(XM_STACK);
	if (!st) {
		f_close(&xm_fil);
		return ZW_ENOMEM;
	}
	memset(&d, 0, sizeof(d));
	d.base = flashslot_area(FLASH_MODULE, &d.cap);
	d.erase = xm_erase;
	d.program = xm_program;
	d.progress = xm_progress;
	if (!d.base)
		d.cap = 0;	/* no spare flash: the samples stay in RAM */
	xmstore_begin(&d);
	libxmp_sample_owns = xmstore_owns;
	if (d.cap) {
		libxmp_sample_store = xmstore_put;
		libxmp_stream_open = xmstore_open;
		libxmp_stream_write = xmstore_write;
		libxmp_stream_close = xmstore_close;
	}
	audio_hold();	/* flash writes stop core 1 */
	run_on_stack(xo_call, (uint8_t *)(((uintptr_t)st + XM_STACK) & ~(uintptr_t)7));
	libxmp_sample_store = NULL;
	libxmp_stream_open = NULL;
	r = xo_result;
	if (xmstore_end() && r == ZW_OK) {
		xmplay_close();
		r = ZW_ECANCEL;
	}
	audio_release();
	free(st);
	f_close(&xm_fil);
	drain_keys();
	return r;
}

/* load and play entry i (a .MOD or .SID); 0 ok */
static int play_entry(int i)
{
	entry_t *e = &ent[i];
	static char path[300];
	uint32_t size, max = e->type == T_SID ? MAX_SID : e->type == T_MID ? MAX_MID :
			     e->type == T_XM ? 0xffffffffu : MAX_MOD;
	uint32_t fmax = flashslot_max(FLASH_MODULE);
	int r;

	stop_all();
	mod_in_flash = 0;
	if (e->type == T_DIR)
		return -1;
	if (e->type == T_MOD && fmax > max)
		max = fmax;	/* big ones play from flash */
	if (e->size > max) {
		snprintf(status, sizeof(status), "%s: too big (%lu KB, %lu KB at most)", e->name,
			 (unsigned long)(e->size / 1024), (unsigned long)(max / 1024));
		return -1;
	}
	snprintf(status, sizeof(status), "Loading %s...", e->name);
	draw();
	snprintf(path, sizeof(path), "%s/%s", dir, e->name);
	if (e->type == T_MOD && (e->size > FLASH_MOD_MIN || e->size > MAX_MOD) && fmax >= e->size) {
		/* a big module: from spare flash (the last one is kept there) */
		const uint8_t *fp = mod_flash(path, e, &size);
		if (!fp) {
			snprintf(status, sizeof(status), "%s: could not put it in flash", e->name);
			return -1;
		}
		r = modplay_open((uint8_t *)fp, size, audio_rate());
		if (r < 0) {
			snprintf(status, sizeof(status), "%s: not a MOD file it can play", e->name);
			return -1;
		}
		mod_in_flash = 1;
		play_type = T_MOD;
		playing = i;
		status[0] = 0;
		audio_set_source(modplay_render, NULL);
		return 0;
	}
	if (e->type == T_XM) {
		r = xm_open(path);
		if (r < 0) {
			uint32_t fr, big;
			xmplay_close();
			heap_free(&fr, &big);
			if (r == ZW_ENOMEM)
				snprintf(status, sizeof(status), "%s: not enough memory (%lu KB free)", e->name,
					 (unsigned long)(fr / 1024));
			else if (r == ZW_ECANCEL)
				snprintf(status, sizeof(status), "%s: stopped (or the flash write failed)", e->name);
			else if (r == ZW_ENOTFOUND)
				snprintf(status, sizeof(status), "%s: cannot open", e->name);
			else
				snprintf(status, sizeof(status), "%s: not a module it can play", e->name);
			return -1;
		}
		mod_in_flash = xmstore_used() > 0;
		play_type = T_XM;
		playing = i;
		status[0] = 0;
		audio_set_source(xmplay_render, NULL);
		return 0;
	}
	r = store_read_alloc(path, max, &file_data, &size);
	if (r == ZW_ENOMEM) {	/* give the heap's free space back together, and try once more */
		malloc_trim(0);
		r = store_read_alloc(path, max, &file_data, &size);
	}
	if (r == ZW_ENOMEM) {
		uint32_t fr, big;
		heap_free(&fr, &big);
		snprintf(status, sizeof(status), "%s: not enough memory (%lu KB, %lu KB free)", e->name,
			 (unsigned long)(e->size / 1024), (unsigned long)(big / 1024));
		return -1;
	}
	if (r < 0) {
		stop_all();
		snprintf(status, sizeof(status), "%s: %s", e->name, r == ZW_ENOTFOUND ? "cannot open" : "read error");
		return -1;
	}
	if (e->type == T_SID) {
		r = sidplay_open(file_data, size, audio_rate(), 0);
		free(file_data);	/* sidplay keeps its own copy, in one block */
		file_data = NULL;
	} else if (e->type == T_MID) {
		uint32_t flen;
		const uint8_t *fnt = midi_font(&flen);
		r = midiplay_open(file_data, size, fnt, flen, audio_rate());
	} else
		r = modplay_open(file_data, size, audio_rate());
	if (r < 0) {
		stop_all();
		snprintf(status, sizeof(status), r == ZW_ENOMEM ? "%s: not enough memory" : "%s: not a %s file it can play",
			 e->name, tag_of(e));
		return -1;
	}
	play_type = e->type;
	playing = i;
	status[0] = 0;
	audio_set_source(play_source(), NULL);
	return 0;
}

/* the next (dir +1) or previous (-1) playable file after entry i;
 * -1 if there is none */
static int find_track(int i, int step)
{
	int k;
	for (k = i + step; k >= 0 && k < nent; k += step)
		if (playable(ent[k].type))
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
	audio_set_source(paused ? NULL : play_source(), NULL);
}

/* SID: the previous / next tune in the file */
static void move_tune(int step)
{
	sidplay_info_t si;
	int t;
	if (playing < 0 || play_type != T_SID)
		return;
	sidplay_info(&si);
	t = si.subtune + step;
	if (si.subtunes <= 1) {
		strcpy(status, "Only one tune in this file");
		return;
	}
	if (t < 1 || t > si.subtunes)
		return;
	audio_set_source(NULL, NULL);
	sidplay_subtune(t);
	status[0] = 0;
	if (!paused)
		audio_set_source(sidplay_render, NULL);
}

/* drop keys pressed while busy: they are stale now */
void drain_keys(void)
{
	int c, st;
	while (kbd_read(&c, &st))
		;
}

/* SID: go to ms into the tune, showing how far it has got; Esc stops
 * there.  Back means from the start again, so it can take a while. */
static void sid_seek(uint32_t to)
{
	sidplay_info_t si;
	uint32_t step = audio_rate(), shown = 0;
	int c, st, stop = 0;

	audio_set_source(NULL, NULL);
	sidplay_info(&si);
	if (to < si.played_ms) {
		sidplay_subtune(si.subtune);
		si.played_ms = 0;
	}
	while (!stop) {
		uint32_t now;
		sidplay_info(&si);
		if (si.played_ms + 1000 / 2 >= to)
			break;
		sidplay_skip(ZW_MIN(step, (uint32_t)((uint64_t)(to - si.played_ms) * audio_rate() / 1000)));
		while (kbd_read(&c, &st))
			if (c == KC_ESC && st == KS_PRESSED)
				stop = 1;
		now = now_ms();
		if (now - shown >= 250) {
			shown = now;
			snprintf(status, sizeof(status), "Seeking %lu:%02lu of %lu:%02lu  (Esc stops)",
				 (unsigned long)(si.played_ms / 60000), (unsigned long)(si.played_ms / 1000 % 60),
				 (unsigned long)(to / 60000), (unsigned long)(to / 1000 % 60));
			draw();
		}
	}
	drain_keys();
	status[0] = 0;
}

/* MOD: position in the song; SID: 10 seconds back or on */
static void move_position(int step)
{
	if (playing < 0)
		return;
	if (play_type == T_SID) {
		sidplay_info_t si;
		uint32_t to, len;
		sidplay_info(&si);
		len = sid_known_len(si.subtune);
		to = step < 0 ? (si.played_ms > 10000 ? si.played_ms - 10000 : 0) : si.played_ms + 10000;
		if (len && to >= len)
			to = len > 1000 ? len - 1000 : 0;	/* not past the end */
		sid_seek(to);
	} else if (play_type == T_MID) {
		midiplay_info_t mi;
		uint32_t to;
		midiplay_info(&mi);
		to = step < 0 ? (mi.played_ms > 10000 ? mi.played_ms - 10000 : 0) : mi.played_ms + 10000;
		if (to >= mi.length_ms)
			to = mi.length_ms > 1000 ? mi.length_ms - 1000 : 0;
		audio_set_source(NULL, NULL);
		midiplay_seek(to);
	} else if (play_type == T_XM) {
		xmplay_info_t xi;
		xmplay_info(&xi);
		audio_set_source(NULL, NULL);
		xmplay_set_position(xi.seq_pos + step);
	} else {
		modplay_info_t mi;
		modplay_info(&mi);
		modplay_set_position(mi.seq_pos + step);
	}
	if (!paused)
		audio_set_source(play_source(), NULL);
}

/* the selected file's size and MD5, to compare with md5sum on a PC */
static void check_file(void)
{
	static FIL f;		/* static: keep the 4 KB stack free */
	entry_t *e;
	static char path[300];
	char hx[33];
	uint8_t *buf, d[16];
	md5_t m;
	UINT got = 0;
	FSIZE_t total = 0;
	FRESULT fr = FR_OK;
	if (!nent || ent[sel].type == T_DIR)
		return;
	e = &ent[sel];
	snprintf(path, sizeof(path), "%s/%s", dir, e->name);
	buf = malloc(16384);
	if (!buf || f_open(&f, path, FA_READ) != FR_OK) {
		free(buf);
		snprintf(status, sizeof(status), "%s: cannot open", e->name);
		return;
	}
	snprintf(status, sizeof(status), "Checking %s...", e->name);
	draw();
	md5_init(&m);
	do {
		fr = f_read(&f, buf, 16384, &got);
		md5_add(&m, buf, got);
		total += got;
	} while (fr == FR_OK && got == 16384);
	f_close(&f);
	free(buf);
	if (fr != FR_OK) {
		snprintf(status, sizeof(status), "%s: read error", e->name);
		return;
	}
	md5_done(&m, d);
	md5_hex(d, hx);
	snprintf(status, sizeof(status), "%lu bytes  MD5 %s", (unsigned long)total, hx);
}

/* ---- SID lengths from Songlengths.md5 (lencache.c) ---- */

static int db_progress(void *ctx, uint32_t done, uint32_t total)
{
	static uint32_t last;
	int k, st, stop = 0;
	uint32_t t = now_ms();
	(void)ctx;
	while (kbd_read(&k, &st))
		if (k == KC_ESC && st == KS_PRESSED)
			stop = 1;
	if (t - last >= 300) {
		last = t;
		snprintf(status, sizeof(status), "Reading song lengths... %lu%%  (Esc skips)",
			 (unsigned long)((uint64_t)done * 100 / (total ? total : 1)));
		draw();
	}
	return stop;
}

/* for the SIDs in this folder: their HVSC fingerprints, then the lengths
 * from the cache on the card or, the first time, from the list */
static void find_lengths(void)
{
	sl_want_t *w;
	uint8_t *buf;
	int i, n = 0, nsid = 0;
	lens_note[0] = 0;
	for (i = 0; i < nent; ++i)
		if (ent[i].type == T_SID)
			nsid++;
	if (!nsid)
		return;
	w = malloc(sizeof(sl_want_t) * (size_t)nsid);
	buf = malloc(MAX_SID);
	if (!w || !buf) {
		free(w);
		free(buf);
		return;
	}
	for (i = 0; i < nent; ++i) {
		static char path[300];
		uint32_t sz;
		if (ent[i].type != T_SID)
			continue;
		snprintf(path, sizeof(path), "%s/%s", dir, ent[i].name);
		if (store_read_into(path, buf, MAX_SID, &sz) == 0 && songlen_sid_fingerprint(buf, sz, w[n].md5) == 0) {
			w[n].tag = (int16_t)i;
			n++;
		}
	}
	free(buf);
	lencache_lookup(w, n, db_progress, NULL, lens_note, sizeof(lens_note));
	for (i = 0; i < n; ++i) {
		if (w[i].ms) {
			ent[w[i].tag].len_ms = w[i].ms;
			ent[w[i].tag].nlen = w[i].n;
		}
	}
	free(w);
	drain_keys();
	status[0] = 0;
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
	if (!p || p == dir)
		return;		/* already at /SIMIMOD */
	{
		char was[256];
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
	case ',': case '<': case KC_PGUP: move_tune(-1); break;
	case '.': case '>': case KC_PGDN: move_tune(1); break;
	case 's': case 'S': {
		int b = modplay_blend();
		modplay_set_blend(b == 0 ? 25 : b == 25 ? 50 : 0);
		xmplay_set_blend(modplay_blend());
		settings_touch();
		break;
	}
	case 'l': case 'L':	/* SID without a known length: the longest it plays */
		sid_limit_s = sid_limit_s == 300 ? 600 : sid_limit_s == 600 ? 1200 : sid_limit_s == 1200 ? 0 : 300;
		settings_touch();
		break;
	case '0': stop_all(); screen = S_LIST; strcpy(status, "Stopped"); break;
	}
}

static void key(int code)
{
	/* both screens */
	switch (code) {
	case '+': case '=': audio_set_volume(audio_volume() + 1); settings_touch(); return;
	case '-': case '_': audio_set_volume(audio_volume() - 1); settings_touch(); return;
	case 'M': loader_menu(); return;		/* Shift+M */
	case 'R': restart(); return;			/* Shift+R */
	case 'O': power_off(); return;			/* Shift+O */
	case 'F': ftp_mode(); ctrl_down = 0; return;	/* Shift+F */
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
	case 'c': case 'C': check_file(); break;
	case 'e': case 'E':	/* edit a module */
		if (nent && ent[sel].type == T_MOD) {
			static char ep[300];
			snprintf(ep, sizeof(ep), "%s/%s", dir, ent[sel].name);
			edit_run(ep);
			ctrl_down = 0;	/* its release went to the editor */
		}
		break;
	case 'n': case 'N':	/* Ctrl+N: a new module */
		if (ctrl_down) {
			edit_run(NULL);
			ctrl_down = 0;
		}
		break;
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
	uint32_t last_draw = 0;

	lcd_init();
	kbd_init();
	audio_init(RATE);
	strcpy(status, "Starting...");
	draw();

	if (f_mount(&fs, "", 1) == FR_OK) {
		card_ok = 1;
		f_mkdir(MUSIC_DIR);	/* made the first time (already there: nothing happens) */
	}
	settings_load();
	load_dir();
	{
		uint32_t fr, big;
		heap_free(&fr, &big);
		snprintf(status, sizeof(status), "Largest file that fits in RAM: %lu KB", (unsigned long)(big / 1024));
	}
	battery = kbd_battery();
	last_battery_ms = now_ms();
	last_key_ms = now_ms();
	draw();

	for (;;) {
		int code, state, dirty = 0;
		uint32_t t = now_ms();
		while (kbd_read(&code, &state)) {
			last_key_ms = t;	/* t, not now_ms(): later than t, t - last_key_ms would wrap round */
			if (code == KC_CTRL) {
				ctrl_down = state == KS_PRESSED || state == KS_HOLD;
				continue;
			}
			if (state == KS_PRESSED ||
			    (state == KS_HOLD && (code == KC_UP || code == KC_DOWN || code == '+' || code == '-'))) {
				key(code);
				dirty = 1;
			}
		}
		if (t - last_battery_ms >= 30000) {
			last_battery_ms = t;
			battery = kbd_battery();
			dirty = 1;
		}
		/* end of the song: on to the next one, or stop */
		if (playing >= 0 && !paused) {
			int ended = 0, k;
			if (play_type == T_SID) {
				sidplay_info_t si;
				sidplay_info(&si);
				uint32_t len = sid_known_len(si.subtune);
				int done = len ? si.played_ms >= len :
					   (si.silent_ms >= QUIET_END_MS ||
					    (sid_limit_s && si.played_ms >= (uint32_t)sid_limit_s * 1000));
				if (done) {
					if (si.subtune < si.subtunes) {	/* the next tune in the file */
						audio_set_source(NULL, NULL);
						sidplay_subtune(si.subtune + 1);
						audio_set_source(sidplay_render, NULL);
					} else {
						ended = 1;
					}
				}
			} else if (play_type == T_MID) {
				midiplay_info_t mi;
				midiplay_info(&mi);
				ended = mi.ended;
			} else if (play_type == T_XM) {
				xmplay_info_t xi;
				xmplay_info(&xi);
				ended = xi.ended;
			} else {
				modplay_info_t mi;
				modplay_info(&mi);
				ended = mi.ended;
			}
			if (ended) {
				k = find_track(playing, 1);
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
		/* idle switch-off: 5 minutes with no key and no music.  Times are
		 * compared signed, so a time set later than t counts as just now. */
		if ((playing >= 0 && !paused) || tone_mode) {
			last_key_ms = t;
		} else if ((int32_t)(t - last_key_ms) < 0) {
			/* set during this pass (after FTP mode, the editor, a key):
			 * newer than t, so leave it; t is stale */
		} else if (t - last_key_ms >= OFF_MS) {
			power_off();
			last_key_ms = now_ms();	/* the keyboard could not switch off */
			dirty = 1;
		} else if (t - last_key_ms >= OFF_MS - OFF_WARN_MS) {
			snprintf(status, sizeof(status), "Switching off in %lu s (press a key)",
				 (unsigned long)((OFF_MS - (t - last_key_ms) + 999) / 1000));
			if (t - last_draw >= 1000)
				dirty = 1;
		} else if (!strncmp(status, "Switching off in", 16)) {
			status[0] = 0;
			dirty = 1;
		}
		/* settings: saved 3 s after the last change */
		if (settings_changed && (int32_t)(t - settings_changed) >= 3000 && card_ok)
			settings_save();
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
