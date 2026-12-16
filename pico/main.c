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
#include "cyw43_country.h"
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
#include "strmplay.h"
#include "strmio.h"
#include "cover.h"
#include "psram.h"
#include "psstore.h"
#include "hardware/clocks.h"
#include "sidplay.h"
#include "sm_md5.h"
#include "songlen.h"
#include "present.h"
#if SIMIMOD_BT
#include "bt.h"
#endif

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

enum { T_DIR, T_MOD, T_SID, T_MID, T_XM, T_STR };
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
#if SIMIMOD_BT
static int bt_screen;		/* the Bluetooth page is showing (Shift+B) */
static void draw_bt(void);
#endif
static uint8_t *file_data;		/* the file playing (heap) */
static int mod_in_flash;		/* the module playing is in flash */
static int play_type;			/* T_MOD, T_SID, T_MID, T_XM or T_STR */
uint32_t last_key_ms;		/* for the idle switch-off */
static char font_note[64];		/* which SoundFont MIDI uses */
extern const uint8_t basicfont[];
extern const uint32_t basicfont_len;
/* sid_limit_s: a SID without a known length ends at this (0 never); see settings */
static char lens_note[48];		/* what the song length lookup found */
static int playing = -1;		/* entry playing, -1 none */
static int paused;

static const char *type_tag[] = { "DIR", "MOD", "SID", "MID", "XM", "WAV" };

/* the list's tag: S3M, XM and IT share a type */
static const char *tag_of(const entry_t *e)
{
	if (e->type == T_XM) {
		const char *d = strrchr(e->name, '.');
		return d && !strcasecmp(d, ".IT") ? "IT" : d && !strcasecmp(d, ".S3M") ? "S3M" : "XM";
	}
	if (e->type == T_STR) {
		const char *d = strrchr(e->name, '.');
		return d && !strcasecmp(d, ".MP3") ? "MP3" : d && !strcasecmp(d, ".FLAC") ? "FLAC" : "WAV";
	}
	return type_tag[e->type];
}

static int playable(int t) { return t == T_MOD || t == T_SID || t == T_MID || t == T_XM || t == T_STR; }

/* the decoder for a T_STR entry */
static int strm_kind(const char *name)
{
	const char *d = strrchr(name, '.');
	return d && !strcasecmp(d, ".MP3") ? STRM_MP3 : d && !strcasecmp(d, ".FLAC") ? STRM_FLAC : STRM_WAV;
}

/* free heap: total and (roughly) the largest block, by trying */
#include <malloc.h>
/* core 0's 4 KB stack (interrupts use it too, Bluetooth's among them):
 * filled with a pattern at start, so the part never written shows */
#define STACK_FILL 0x5a5a5a5au
extern uint32_t __StackBottom;
static void __attribute__((noinline)) stack_paint(void)
{
	uint32_t *p = &__StackBottom, *sp = (uint32_t *)__builtin_frame_address(0) - 32;
	while (p < sp)
		*p++ = STACK_FILL;
}

static uint32_t stack_unused(void)
{
	const uint32_t *p = &__StackBottom;
	uint32_t n = 0;
	while (p[n] == STACK_FILL && n < 1024)
		n++;
	return n * 4;
}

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
static int autoplay;		/* moving the cursor plays the file it lands on */
static int bt_auto;		/* Bluetooth: connect to the last headphones at start */
static int psram_ok;		/* the PSRAM answered and passed its check at boot */
static int xm_in_psram;		/* the module playing has its samples there */
static volatile uint32_t ps_bytes, ps_us;	/* PSRAM read while playing (core 1 counts) */
#define COVER_BOX 112
static uint8_t cover_px[COVER_BOX * COVER_BOX];	/* RGB332, for the overlay */
static int cover_ok, cover_w, cover_h;
static uint32_t cover_gen;
static const char *cover_from;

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
		else if (sscanf(p, "autoplay=%d", &v) == 1)
			autoplay = v != 0;
		else if (sscanf(p, "bluetooth=%d", &v) == 1)
			bt_auto = v != 0;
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
	int n = snprintf(b, sizeof(b), "volume=%d\nsid_limit=%d\nmod_blend=%d\nautoplay=%d\nbluetooth=%d\n%s%s%s",
			 audio_volume(), sid_limit_s, modplay_blend(), autoplay, bt_auto, cfg_font[0] ? "soundfont=" : "", cfg_font,
			 cfg_font[0] ? "\n" : "");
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
	if (!strcasecmp(d, ".WAV") || !strcasecmp(d, ".MP3") || !strcasecmp(d, ".FLAC"))
		return T_STR;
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
	txt_fit(100, 13, FONT_SMALLL, s, SCREEN_W - (autoplay ? 190 : 150), WHITE);
#if SIMIMOD_BT
	if (bt_state() == BT_STREAMING)
		txt_right(SCREEN_W - (battery >= 0 ? (autoplay ? 90 : 44) : (autoplay ? 44 : 4)), 13, FONT_SMALLL, "BT", WHITE);
#endif
	if (battery >= 0) {
		snprintf(s, sizeof(s), "%s%d%%%s", autoplay ? "AUTO  " : "", battery & 0x7f, (battery & 0x80) ? "+" : "");
		txt_right(SCREEN_W - 4, 13, FONT_SMALLL, s, WHITE);
	} else if (autoplay) {
		txt_right(SCREEN_W - 4, 13, FONT_SMALLL, "AUTO", WHITE);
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
#if SIMIMOD_BT
	if (bt_state() == BT_STREAMING) {
		bt_stats_t bs;
		bt_stats(&bs);
		snprintf(s, sizeof(s), "%lu Hz vol %d/%d core1 %d%% BT %d%% gap %lu skip %lu", (unsigned long)audio_rate(),
			 audio_volume(), AUDIO_VOL_MAX, audio_load(), bs.load_pc, (unsigned long)bs.gaps,
			 (unsigned long)bs.skips);
	}
#endif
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
		 xm_in_psram ? ", samples in PSRAM" : mod_in_flash ? ", samples in flash" : "", ent[playing].name);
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
	if (xm_in_psram) {	/* what the samples cost: read rate, and core 1's time waiting */
		static uint32_t last_t, last_b, last_us, kbs, pc;
		uint32_t t = now_ms();
		if (t - last_t >= 1000) {
			uint32_t b = ps_bytes, us = ps_us;
			kbs = (b - last_b) / 1024 * 1000 / (t - last_t);
			pc = (us - last_us) / 10 / (t - last_t);
			last_t = t;
			last_b = b;
			last_us = us;
		}
		snprintf(s, sizeof(s), "PSRAM: %lu KB/s, core 1 waits %lu%% of the time", (unsigned long)kbs,
			 (unsigned long)pc);
		txt(8, y, FONT_SMALLL, s, BLACK);
	} else {
		txt(8, y, FONT_SMALLL, "At the end it goes on to the next file.", BLACK);
	}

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

static void draw_play_str(void)
{
	char s[160];
	strm_info_t si;
	int y = TOP_H + 26;

	int tw = SCREEN_W - 16;	/* text width: less beside a cover */

	strm_info(&si);
	if (cover_ok) {	/* top right, centred in its box */
		ov_add(SCREEN_W - 8 - COVER_BOX + (COVER_BOX - cover_w) / 2, TOP_H + 8 + (COVER_BOX - cover_h) / 2,
		       cover_w, cover_h, cover_px, cover_gen);
		tw -= COVER_BOX + 8;
	}
	txt_fit(8, y, FONT_TITLEL, si.title[0] ? si.title : ent[playing].name, tw, BLACK);
	y += 22;
	if (si.artist[0]) {
		txt_fit(8, y, FONT_TEXTL, si.artist, tw, BLACK);
		y += 20;
	}
	txt_fit(8, y, FONT_SMALLL, ent[playing].name, tw, BLACK);
	y += 16;
	txt_fit(8, y, FONT_SMALLL, si.format, tw, BLACK);
	y += 22;
	if (cover_ok && y < TOP_H + 8 + COVER_BOX + 20)
		y = TOP_H + 8 + COVER_BOX + 20;	/* the time line below the cover */
	time_line(y, si.played_ms, si.length_ms, si.length_ms != 0);
	y += 46;
	if (si.starved) {
		snprintf(s, sizeof(s), "The card fell behind %lu times", (unsigned long)si.starved);
		txt(8, y, FONT_SMALLL, s, BLACK);
	}
	y += 18;
	txt(8, y, FONT_SMALLL, "At the end it goes on to the next file.", BLACK);

	audio_panel(FOOT_Y);
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Space pause  Left/Right 10 s  Up/Down file", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "+/- volume  Esc list (keeps playing)", BLACK);
}

static void draw_play(void)
{
	if (play_type == T_STR) {
		draw_play_str();
		return;
	}
	if (play_type == T_SID)
		draw_play_sid();
	else if (play_type == T_MID)
		draw_play_mid();
	else if (play_type == T_XM)
		draw_play_xm();
	else
		draw_play_mod();
}

/* ---- F5: the keys for the screen it was pressed on ---- */

static int help_on, help_top;

typedef struct { const char *k, *d; } help_t;

static const help_t help_list[] = {
	{ "Up/Down", "move (PgUp/PgDn, Home/End: further)" },
	{ "Enter", "open the folder, or play the file" },
	{ "Esc, Bksp", "up a folder" },
	{ "Shift+M", "back to the shell (the UF2 loader's menu)" },
	{ "P", "the now-playing screen" },
	{ "A", "auto play on/off: plays what the cursor stops on" },
	{ "S", "search: type part of a name, Enter, Esc cancels" },
	{ "N, Shift+N", "the next / previous match" },
	{ "C", "the file's size and MD5" },
	{ "E", "edit the .MOD (F5 there: its keys)" },
	{ "Ctrl+N", "a new module" },
	{ "1 2 3 4", "test tones: both, left, right, 440/660 Hz" },
	{ "0, Space", "stop" },
	{ "+ / -", "volume" },
	{ "Shift+F", "FTP mode (Esc stops it); country=XX in config_ftp.conf" },
#if SIMIMOD_BT
	{ "Shift+B", "Bluetooth headphones: S search, Enter connect" },
#endif
	{ "Shift+R", "restart" },
	{ "Shift+O", "switch off" },
	{ "Shift+T", "test the 8 MB PSRAM (speed, all of it)" },
	{ "F5", "this page" },
};

static const help_t help_play[] = {
	{ "Space", "pause / go on" },
	{ "Left/Right", "trackers: position back/on; others: 10 s" },
	{ "Up/Down", "the previous / next file" },
	{ ", . (PgUp/Dn)", "SID: the previous / next tune in the file" },
	{ "S", "MOD, XM, IT, S3M: stereo blend (hard, 25%, mono)" },
	{ "L", "SID with no known length: 5/10/20 min, never" },
	{ "0", "stop" },
	{ "Esc, Bksp", "the list (it keeps playing; >> marks it)" },
	{ "Shift+M", "back to the shell (the UF2 loader's menu)" },
	{ "+ / -", "volume" },
	{ "Shift+F/R/O", "FTP, restart, off" },
#if SIMIMOD_BT
	{ "Shift+B", "Bluetooth headphones" },
#endif
	{ "F5", "this page" },
};

#define HELP_Y  (TOP_H + 30)
#define HELP_LH 16
#define HELP_N  ((SCREEN_H - 24 - HELP_Y) / HELP_LH)

static void help_lines(const help_t **h, int *n)
{
	if (screen == S_PLAY && playing >= 0) {
		*h = help_play;
		*n = (int)ZW_COUNT(help_play);
	} else {
		*h = help_list;
		*n = (int)ZW_COUNT(help_list);
	}
}

static void draw_help_page(void)
{
	const help_t *h;
	int n, i;
	help_lines(&h, &n);
	txt(8, TOP_H + 18, FONT_TEXTL, screen == S_PLAY && playing >= 0 ? "Keys: playing" : "Keys: the list", BLACK);
	for (i = 0; i < HELP_N && help_top + i < n; ++i) {
		int y = HELP_Y + 12 + i * HELP_LH;
		txt_fit(8, y, FONT_SMALLL, h[help_top + i].k, 92, BLACK);
		txt_fit(104, y, FONT_SMALLL, h[help_top + i].d, SCREEN_W - 112, BLACK);
	}
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 20, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, n > HELP_N ? "Up/Down more   any other key: back" : "Any key: back",
	    BLACK);
}

static void key_help(int code)
{
	const help_t *h;
	int n;
	help_lines(&h, &n);
	if (code == KC_UP || code == KC_PGUP) {
		help_top -= code == KC_UP ? 1 : HELP_N;
		if (help_top < 0)
			help_top = 0;
	} else if (code == KC_DOWN || code == KC_PGDN) {
		help_top += code == KC_DOWN ? 1 : HELP_N;
		if (help_top > n - HELP_N)
			help_top = n > HELP_N ? n - HELP_N : 0;
	} else {
		help_on = 0;
	}
}

void draw(void)
{
	char s[160];
	int i, y;

	memset(fb, 0, sizeof(fb));
	ov_clear();
	top_bar();
	if (help_on) {
		draw_help_page();
		lcd_present(fb);
		return;
	}
#if SIMIMOD_BT
	if (bt_screen) {
		draw_bt();
		lcd_present(fb);
		return;
	}
#endif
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
		txt(8, y + 36, FONT_SMALLL, "Put .MOD .XM .IT .S3M .SID .MID .MP3 .FLAC .WAV there.", BLACK);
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
	txt(4, SCREEN_H - 20, FONT_SMALLL, "Enter play  A auto  S search  N/Shift+N next/prev  E edit", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "Ctrl+N new  C check  1-4 tones  0 stop  Shift+F/B/R/O/M", BLACK);
	lcd_present(fb);
}

/* ------------------------------------------------------------------ */


/* before a reboot or power off: stop, and save settings not yet saved */
static void shut_down(const char *msg)
{
	stop_all();
#if SIMIMOD_BT
	bt_stop();	/* keys saved, radio off */
#endif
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

/* country=XX in config_ftp.conf: the Wi-Fi rules (channels, power) for
 * where you are.  Not set: the CYW43's worldwide set, which leaves out
 * channels 12 and 13 (allowed in the UK and most of Europe).  Only the
 * codes the CYW43 firmware knows; UK is taken as GB. */
static const char cc_known[] = "AUATBEBRCACLCNCOCZDKEEFIFRDEGRHKHUISINILITJPKELVLILTLUMYMTMXNLNZNGNO"
			       "PEPHPLPTSGSKSIZAKRESSECHTWTHTRGBUS";
static char cc_str[24];		/* what the FTP screen says about it */
static int cc_set;		/* country= given and understood */

static uint32_t conf_country(const char *conf)
{
	char v[16];
	int i;
	cc_set = 0;
	if (conf_get(conf, "country", v, sizeof(v)) || !v[0]) {
		strcpy(cc_str, "worldwide (no country=)");
		return CYW43_COUNTRY_WORLDWIDE;
	}
	for (i = 0; v[i]; ++i)
		if (v[i] >= 'a' && v[i] <= 'z')
			v[i] -= 32;
	if (!strcmp(v, "UK"))
		strcpy(v, "GB");
	if (strlen(v) == 2)
		for (i = 0; cc_known[i]; i += 2)
			if (cc_known[i] == v[0] && cc_known[i + 1] == v[1]) {
				cc_set = 1;
				snprintf(cc_str, sizeof(cc_str), "%s", v);
				return CYW43_COUNTRY(v[0], v[1], 0);
			}
	snprintf(cc_str, sizeof(cc_str), "worldwide (%.4s unknown)", v);
	return CYW43_COUNTRY_WORLDWIDE;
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
		y += 20;
		snprintf(s, sizeof(s), "Country: %s", cc_str);
		txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
	} else if (net < 0) {
		const char *why = net == FTPNET_ERR_AUTH ? "wrong Wi-Fi password" :
				  net == FTPNET_ERR_NONET ? "network not found" :
				  net == FTPNET_ERR_INIT ? "Wi-Fi chip did not start" :
				  net == FTPNET_ERR_LISTEN ? "cannot open port 21" : "could not join";
		snprintf(s, sizeof(s), "Wi-Fi: %s", why);
		txt_fit(8, y, FONT_TEXTL, s, SCREEN_W - 16, BLACK);
		y += 20;
		txt_fit(8, y, FONT_SMALLL, "Check " FTP_CONF " (ssid, password)", SCREEN_W - 16, BLACK);
		if (net != FTPNET_ERR_AUTH && net != FTPNET_ERR_LISTEN) {
			/* a router on channel 12 or 13 is not seen under the
			 * worldwide rules */
			y += 18;
			snprintf(s, sizeof(s), "Country: %s", cc_str);
			txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
			y += 16;
			txt_fit(8, y, FONT_SMALLL, cc_set ? "Is it right for where you are?"
							  : "Add country=XX (e.g. GB): needed for channels 12-13",
				SCREEN_W - 16, BLACK);
		}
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
#if SIMIMOD_BT
	bt_stop();	/* Wi-Fi or Bluetooth, not both */
	ftpnet_start(ssid, wpass, user, pass, conf_country(conf), bt_radio_up());
#else
	ftpnet_start(ssid, wpass, user, pass, conf_country(conf), 0);
#endif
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
#if SIMIMOD_BT
	if (bt_auto && !off_after)
		bt_start(NULL, 1);
#endif
	last_key_ms = now_ms();
	if (off_after)
		power_off();
}

/* ---- Bluetooth headphones (Shift+B) ---- */

#if SIMIMOD_BT
static void pause_toggle(void);
static int bt_sel;
static int bt_show_log;		/* L: the event log instead of the list */
static int bt_was;		/* bt_state() at the last look */

static bt_dev_t bt_d[BT_MAX_KEYS + BT_MAX_FOUND];	/* not on the 4 KB stack */

static void draw_bt(void)
{
	char s[160];
	bt_dev_t *d = bt_d;
	int n = bt_list(d, (int)ZW_COUNT(bt_d)), i, y = TOP_H + 22, st = bt_state();
	bt_stats_t bs;
	txt(8, y, FONT_TITLEL, "Bluetooth headphones", BLACK);
	y += 20;
	txt_fit(8, y, FONT_TEXTL, st == BT_OFF ? "Off (o: switch on)" : bt_msg(), SCREEN_W - 16, BLACK);
	y += 16;
	if (st == BT_STREAMING || st == BT_CONNECTING) {
		snprintf(s, sizeof(s), "%s %s", st == BT_STREAMING ? "To:" : "Trying:", bt_peer());
		txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
	}
	y += 14;
	if (st == BT_STREAMING) {
		bt_stats(&bs);
		snprintf(s, sizeof(s), "%lu Hz SBC, bitpool %d, %d frames a packet, core 0 %d%%", (unsigned long)bs.rate,
			 bs.bitpool, bs.frames, bs.load_pc);
		txt_fit(8, y, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
		snprintf(s, sizeof(s), "Waiting %lu ms gaps %lu skips %lu restarts %lu packets %lu stack %lu",
			 (unsigned long)bs.buffered_ms, (unsigned long)bs.gaps, (unsigned long)bs.skips,
			 (unsigned long)bs.redos, (unsigned long)bs.packets, (unsigned long)stack_unused());
		txt_fit(8, y + 14, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
		snprintf(s, sizeof(s), "Packets/s %lu (need %lu)  longest: poll gap %lu ms, send wait %lu ms",
			 (unsigned long)bs.pk_rate, (unsigned long)bs.pk_need, (unsigned long)bs.poll_gap_ms,
			 (unsigned long)bs.wait_ms);
		txt_fit(8, y + 28, FONT_SMALLL, s, SCREEN_W - 16, BLACK);
	}
	y += 36;
	if (bt_show_log) {	/* L: the last events, newest first */
		const char *ln;
		for (i = 0; i < 8 && bt_log(i, &ln); ++i)
			txt_fit(8, y + 15 + i * ROW_H, FONT_SMALLL, ln, SCREEN_W - 16, BLACK);
		gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
		txt(4, SCREEN_H - 20, FONT_SMALLL, "Event log, newest first (L: the list again)", BLACK);
		txt(4, SCREEN_H - 5, FONT_SMALLL, "S search  Enter connect  D disconnect  o on/off", BLACK);
		return;
	}
	if (bt_sel >= n)
		bt_sel = n ? n - 1 : 0;
	if (!n)
		txt_fit(8, y + 15, FONT_SMALLL, "No headphones yet: S searches (pairing mode on them first)", SCREEN_W - 16, BLACK);
	for (i = 0; i < n && i < 8; ++i) {
		int ry = y + i * ROW_H, c = BLACK;
		if (i == bt_sel) {
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, ry, SCREEN_W, ROW_H, BLACK);
			c = WHITE;
		}
		txt(8, ry + 15, FONT_SMALLL, d[i].paired ? "paired" : "new", c);
		txt_fit(60, ry + 15, FONT_TEXTL, d[i].name, SCREEN_W - 68, c);
	}
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 34, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 20, FONT_SMALLL, "S search  Enter connect  D disconnect  X forget", BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, "o on/off  L log  +/- volume  Esc back (music plays on)", BLACK);
}

static void key_bt(int code)
{
	bt_dev_t *d = bt_d;
	int n = bt_list(d, (int)ZW_COUNT(bt_d)), st = bt_state();
	switch (code) {
	case KC_ESC: case KC_BS: case 'B': bt_screen = 0; break;
	case 'l': case 'L': bt_show_log = !bt_show_log; break;
	case KC_UP: if (bt_sel > 0) bt_sel--; break;
	case KC_DOWN: if (bt_sel < n - 1 && bt_sel < 7) bt_sel++; break;
	case 's': case 'S':
		if (st == BT_OFF)
			bt_start(NULL, 0);	/* it searches once it is up: press S again */
		else
			bt_scan();
		break;
	case KC_ENTER:
		if (!n || bt_sel >= n)
			break;
		if (st == BT_OFF)
			bt_start(d[bt_sel].addr, 0);
		else if (st == BT_STREAMING || st == BT_CONNECTING)
			strcpy(status, "Disconnect first (D)");
		else
			bt_connect(d[bt_sel].addr);
		break;
	case 'd': case 'D':
		bt_disconnect();
		bt_auto = 0;
		settings_touch();
		break;
	case 'x': case 'X':
		if (n && bt_sel < n && d[bt_sel].paired) {
			if (st == BT_STREAMING || st == BT_CONNECTING)
				bt_disconnect();
			bt_forget(d[bt_sel].addr);
		}
		break;
	case 'o':
		if (st == BT_OFF) {
			bt_start(NULL, 0);
		} else {
			bt_stop();
			bt_auto = 0;
			settings_touch();
		}
		break;
	}
}

/* Starting Bluetooth is new and untested on many boards: each step is
 * shown, and kept in two watchdog scratch registers (the loader uses
 * 0 and 1, the boot ROM 4 to 7) with the watchdog on, so a hang while
 * starting restarts simimod, which then says where it stopped and does
 * not try again by itself. */
#define BT_WD_MAGIC 0x5b7e57a7u
static int bt_wd;	/* the watchdog is on for the start */

static void bt_wd_off(void);
static void bt_step_shown(int n, const char *what)
{
	if (!n) {
		bt_wd_off();
		return;
	}
	watchdog_hw->scratch[2] = BT_WD_MAGIC;
	watchdog_hw->scratch[3] = (uint32_t)n;
	if (n >= 100) {		/* a part of a step: kept, not shown */
		if (bt_wd)
			watchdog_update();
		return;
	}
	if (!bt_wd) {
		watchdog_enable(8000, true);
		bt_wd = 1;
	} else {
		watchdog_update();
	}
	snprintf(status, sizeof(status), "Bluetooth %d: %s", n, what);
	draw();
}

static void bt_wd_off(void)
{
	if (!bt_wd)
		return;
	watchdog_disable();
	watchdog_hw->scratch[2] = 0;
	bt_wd = 0;
}

/* main loop: follow the connection */
static int bt_watch(void)
{
	int st = bt_state(), changed = st != bt_was;
	bt_service();
	if (bt_wd) {
		if (st == BT_STARTING) {
			watchdog_update();	/* the main loop runs: not hung */
		} else {
			bt_wd_off();
			if (!strncmp(status, "Bluetooth ", 10))
				status[0] = 0;
		}
	}
	if (changed && st == BT_STREAMING && !bt_auto) {
		bt_auto = 1;	/* reconnect at the next start */
		settings_touch();
	}
	if (bt_dropped() && playing >= 0 && !paused) {
		pause_toggle();	/* not out of the speaker all of a sudden */
		strcpy(status, "Bluetooth lost: paused (Shift+B)");
		changed = 1;
	}
	bt_was = st;
	return changed;
}
#endif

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
	xm_in_psram = 0;
	cover_ok = 0;
	strmio_close();
	free(file_data);
	file_data = NULL;
	audio_set_rate(RATE);	/* back from a file's own rate */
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
	       play_type == T_XM ? xmplay_render : play_type == T_STR ? strm_render : modplay_render;
}

/* ---- the SoundFont for MIDI ---- */

static const uint8_t *font_data;
static uint32_t font_len;

static const char *copy_what = "the SoundFont";
static int no_copy;	/* auto play: nothing is written to flash (it takes a while) */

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
		if (!p && no_copy) {
			font_chosen = 0;	/* copied when played with Enter */
			*len = font_len;
			return font_data;	/* the built-in one for now */
		}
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
	if (!p && no_copy)
		return NULL;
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
	if (writing && no_copy)
		stop = 1;	/* auto play: not the first time, Enter does that */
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

/* fn on a 12 KB stack from the heap; -1 if there is no room for it */
static int on_big_stack(void (*fn)(void))
{
	uint8_t *st = malloc(XM_STACK);
	if (!st)
		return -1;
	run_on_stack(fn, (uint8_t *)(((uintptr_t)st + XM_STACK) & ~(uintptr_t)7));
	free(st);
	return 0;
}

/* .WAV .MP3 .FLAC: opening and seeking also need more than 4 KB (dr_flac's
 * open, dr_wav's seek) */
static const char *so_path;
static int so_type, so_r;
static uint32_t so_ms;
static void so_open(void) { so_r = strmio_open(so_path, so_type); }
static void so_seek(void) { so_r = strmio_seek_ms(so_ms); }

static int strm_start(const char *path, int type)
{
	so_path = path;
	so_type = type;
	if (on_big_stack(so_open))
		return ZW_ENOMEM;
	return so_r;
}

static int strm_seek_to(uint32_t ms)
{
	so_ms = ms;
	if (on_big_stack(so_seek))
		return -1;
	return so_r;
}

/* XM/IT samples in PSRAM when it is there (psram_ok), else in flash */
extern int (*libxmp_sample_external)(const void *p);
extern void (*libxmp_sample_fetch)(const void *src, void *dst, int n);

static int owns_either(const void *p) { return psstore_owns(p) || xmstore_owns(p); }

static void ps_write(uint32_t a, const void *src, uint32_t n) { psram_write(a, src, n); }
static void ps_read(uint32_t a, void *dst, uint32_t n)
{
	uint32_t t = time_us_32();
	psram_read(a, dst, n);
	ps_us += time_us_32() - t;
	ps_bytes += n;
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
	if (psram_ok) {	/* into PSRAM: quick, no flash written */
		static ps_dev_t pd;
		int attempt;
#if SIMIMOD_BT
		bt_hold(1);	/* its 32 KB sound buffer, back after the load */
#endif
		for (attempt = 0; attempt < 2; ++attempt) {
		pd.write = ps_write;
		pd.read = ps_read;
		pd.size = PSRAM_SIZE;
		pd.base = 0xa0000000u;	/* not memory: anything that reads it faults */
		pd.keep_small = 16 * 1024;	/* drums and short loops: read the most */
		/* small samples kept in RAM, read the most; less with Bluetooth
		 * on, whose sound buffer took 32 KB; none at all on a second try,
		 * after a load that ran out of memory */
#if SIMIMOD_BT
		pd.ram_budget = bt_radio_up() ? 32 * 1024 : 64 * 1024;
#else
		pd.ram_budget = 64 * 1024;
#endif
		if (attempt) {
			pd.keep_small = 0;
			pd.ram_budget = 0;
			f_lseek(&xm_fil, 0);
		}
		psstore_begin(&pd);
		libxmp_sample_owns = owns_either;
		libxmp_sample_external = psstore_owns;
		libxmp_sample_fetch = psstore_fetch;
		libxmp_sample_store = psstore_put;
		libxmp_stream_open = psstore_open;
		libxmp_stream_write = psstore_write;
		libxmp_stream_close = psstore_close;
		run_on_stack(xo_call, (uint8_t *)(((uintptr_t)st + XM_STACK) & ~(uintptr_t)7));
		libxmp_sample_store = NULL;
		libxmp_stream_open = NULL;
		r = xo_result;
		if (r != ZW_EIO && r != ZW_ENOMEM)
			break;
		xmplay_close();		/* (whatever the failed load left) */
		malloc_trim(0);
		}
		xm_in_psram = r == ZW_OK;
		free(st);
		f_close(&xm_fil);
#if SIMIMOD_BT
		bt_hold(0);
#endif
		drain_keys();
		return r;
	}
	xm_in_psram = 0;
	memset(&d, 0, sizeof(d));
	d.base = flashslot_area(FLASH_MODULE, &d.cap);
	d.erase = xm_erase;
	d.program = xm_program;
	d.progress = xm_progress;
	if (!d.base)
		d.cap = 0;	/* no spare flash: the samples stay in RAM */
	xmstore_begin(&d);
	libxmp_sample_owns = owns_either;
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

/* ---- cover art for recordings: TJpgDec reading the card ---- */

static FIL cv_fil;
static int cv_open(void *c, const char *p) { (void)c; return f_open(&cv_fil, p, FA_READ) == FR_OK ? 0 : -1; }
static size_t cv_read(void *c, void *d, size_t n)
{
	UINT got = 0;
	(void)c;
	return f_read(&cv_fil, d, (UINT)n, &got) == FR_OK ? got : 0;
}
static int cv_seek(void *c, uint32_t off) { (void)c; return f_lseek(&cv_fil, off) == FR_OK ? 0 : -1; }
static void cv_close(void *c) { (void)c; f_close(&cv_fil); }

static void load_cover(const char *path, const char *name)
{
	static const cover_io_t io = { cv_open, cv_read, cv_seek, cv_close, NULL };
	const char *d = strrchr(name, '.');
	int kind = d && !strcasecmp(d, ".MP3") ? COVER_MP3 : d && !strcasecmp(d, ".FLAC") ? COVER_FLAC : COVER_OTHER;
	cover_ok = !cover_load(&io, path, dir, kind, COVER_BOX, cover_px, &cover_w, &cover_h, &cover_from);
	cover_gen++;
}

/* load and play entry i (a .MOD or .SID); 0 ok */
static int play_entry(int i)
{
	entry_t *e = &ent[i];
	static char path[300];
	uint32_t size, max = e->type == T_SID ? MAX_SID : e->type == T_MID ? MAX_MID :
			     e->type == T_XM || e->type == T_STR ? 0xffffffffu : MAX_MOD;	/* those two stream */
	uint32_t fmax = flashslot_max(FLASH_MODULE);
	int r;

	stop_all();
	mod_in_flash = 0;
	if (e->type == T_DIR)
		return -1;
	if (e->type == T_MOD && psram_ok)
		max = 0xffffffffu;	/* big ones play through libxmp, samples in PSRAM */
	else if (e->type == T_MOD && fmax > max)
		max = fmax;	/* big ones play from flash */
	if (e->size > max) {
		snprintf(status, sizeof(status), "%s: too big (%lu KB, %lu KB at most)", e->name,
			 (unsigned long)(e->size / 1024), (unsigned long)(max / 1024));
		return -1;
	}
	snprintf(status, sizeof(status), "Loading %s...", e->name);
	draw();
	snprintf(path, sizeof(path), "%s/%s", dir, e->name);
	if (e->type == T_STR) {	/* .WAV .MP3 .FLAC: from the card as it plays */
		r = strm_start(path, strm_kind(e->name));
		if (r < 0) {
			snprintf(status, sizeof(status), r == ZW_ENOMEM ? "%s: not enough memory" :
				 r == ZW_EUNSUPPORTED ? "%s: over 96 kHz, convert to 48 kHz" :
				 r == ZW_ENOTFOUND ? "%s: cannot open" : "%s: not a file it can play", e->name);
			return -1;
		}
		audio_set_rate(strm_rate());
		load_cover(path, e->name);
		play_type = T_STR;
		playing = i;
		status[0] = 0;
		audio_set_source(strm_render, NULL);
		return 0;
	}
	if (e->type == T_MOD && (e->size > FLASH_MOD_MIN || e->size > MAX_MOD) && psram_ok) {
		/* a big .MOD: libxmp plays it, its samples in PSRAM (no flash
		 * written); micromod keeps the small ones and the editor */
		r = xm_open(path);
		if (r < 0) {
			uint32_t fr, big;
			xmplay_close();
			heap_free(&fr, &big);
			snprintf(status, sizeof(status), r == ZW_ENOMEM ? "%s: not enough memory (%lu KB free)" :
				 r == ZW_EIO ? "%s: could not load it (out of memory? %lu KB free)" :
				 "%s: not a module it can play", e->name, (unsigned long)(fr / 1024));
			return -1;
		}
		mod_in_flash = 0;
		play_type = T_XM;
		playing = i;
		status[0] = 0;
		audio_set_source(xmplay_render, NULL);
		return 0;
	}
	if (e->type == T_MOD && (e->size > FLASH_MOD_MIN || e->size > MAX_MOD) && fmax >= e->size) {
		/* a big module: from spare flash (the last one is kept there) */
		const uint8_t *fp = mod_flash(path, e, &size);
		if (!fp) {
			snprintf(status, sizeof(status), no_copy ? "%s: Enter to play (copies it into flash first)" :
				 "%s: could not put it in flash", e->name);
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
			else if (r == ZW_EIO)
				snprintf(status, sizeof(status), "%s: could not load it (out of memory? %lu KB free)",
					 e->name, (unsigned long)(fr / 1024));
			else if (r == ZW_ECANCEL)
				snprintf(status, sizeof(status), no_copy ? "%s: Enter to play (its samples go into flash first)" :
					 "%s: stopped (or the flash write failed)", e->name);
			else if (r == ZW_ENOTFOUND)
				snprintf(status, sizeof(status), "%s: cannot open", e->name);
			else
				snprintf(status, sizeof(status), "%s: not a module it can play", e->name);
			return -1;
		}
		mod_in_flash = !xm_in_psram && xmstore_used() > 0;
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
	} else if (play_type == T_STR) {
		strm_info_t si;
		uint32_t to;
		strm_info(&si);
		to = step < 0 ? (si.played_ms > 10000 ? si.played_ms - 10000 : 0) : si.played_ms + 10000;
		if (si.length_ms && to >= si.length_ms)
			to = si.length_ms > 1000 ? si.length_ms - 1000 : 0;
		audio_set_source(NULL, NULL);
		strm_seek_to(to);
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

/* ---- Shift+T: the PSRAM's speed, and a check of all 8 MB ---- */

static char pt_line[15][80];
static int pt_n;

static void pt_add(const char *s)
{
	if (pt_n < (int)ZW_COUNT(pt_line))
		snprintf(pt_line[pt_n++], sizeof(pt_line[0]), "%s", s);
}

static void pt_draw(const char *foot)
{
	int i;
	memset(fb, 0, sizeof(fb));
	ov_clear();
	top_bar();
	txt(8, TOP_H + 18, FONT_TEXTL, "PSRAM test", BLACK);
	for (i = 0; i < pt_n; ++i)
		txt_fit(8, TOP_H + 40 + i * 15, FONT_SMALLL, pt_line[i], SCREEN_W - 16, BLACK);
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 20, SCREEN_W, BLACK);
	txt(4, SCREEN_H - 5, FONT_SMALLL, foot, BLACK);
	lcd_present(fb);
}

/* a word for each address: what is read back must be what was written there */
static inline uint32_t pt_word(uint32_t a, uint32_t salt)
{
	uint32_t x = a * 2654435761u ^ salt;
	x ^= x >> 15;
	x *= 0x2c1b3c6du;
	x ^= x >> 12;
	return x;
}

static void pt_fill(uint32_t *b, uint32_t addr, uint32_t salt)
{
	int i;
	for (i = 0; i < 1024; ++i)
		b[i] = pt_word(addr + (uint32_t)i * 4, salt);
}

static int pt_esc(void)
{
	int k, st, stop = 0;
	while (kbd_read(&k, &st))
		if (k == KC_ESC && st == KS_PRESSED)
			stop = 1;
	return stop;
}

/* 64 KB at addr through the present timing: words wrong (0 good); us taken */
static uint32_t pt_check(uint32_t *w, uint32_t *r, uint32_t addr, uint32_t salt, uint32_t *us)
{
	uint32_t a, bad = 0, t0 = time_us_32();
	for (a = addr; a < addr + 65536; a += 4096) {
		int k;
		psram_read(a, r, 4096);
		pt_fill(w, a, salt);
		for (k = 0; k < 1024; ++k)
			bad += r[k] != w[k];
	}
	if (us)
		*us = time_us_32() - t0;
	return bad;
}

static uint32_t pt_write(uint32_t *w, uint32_t addr, uint32_t salt)
{
	uint32_t a, t0 = time_us_32();
	for (a = addr; a < addr + 65536; a += 4096) {
		pt_fill(w, a, salt);
		psram_write(a, w, 4096);
	}
	return time_us_32() - t0;
}

/* the card: the biggest file here, read in big pieces, then small ones */
static void sd_speed(uint32_t *buf4k)
{
	static FIL f;
	static char path[300];
	char s[96];
	int i, big = -1;
	uint32_t t0, n = 0, sz;
	uint8_t *b;
	for (i = 0; i < nent; ++i)
		if (ent[i].type != T_DIR && (big < 0 || ent[i].size > ent[big].size))
			big = i;
	if (big < 0 || ent[big].size < 65536) {
		pt_add("SD: no file of 64 KB or more here to time");
		return;
	}
	snprintf(path, sizeof(path), "%s/%s", dir, ent[big].name);
	b = malloc(32768);
	if (!b || f_open(&f, path, FA_READ) != FR_OK) {
		free(b);
		pt_add("SD: could not read it");
		return;
	}
	pt_draw("Timing the card...");
	sz = ent[big].size < 1048576 ? ent[big].size : 1048576;
	t0 = time_us_32();
	while (n < sz) {
		UINT got = 0;
		if (f_read(&f, b, 32768, &got) != FR_OK || !got)
			break;
		n += got;
	}
	t0 = time_us_32() - t0;
	{
		uint32_t t1 = time_us_32(), x = 12345;
		for (i = 0; i < 64; ++i) {	/* 512 bytes at places all over it */
			UINT got;
			x = x * 1103515245u + 12345u;
			f_lseek(&f, (FSIZE_t)((x >> 8) % (ent[big].size - 512)));
			f_read(&f, buf4k, 512, &got);
		}
		t1 = time_us_32() - t1;
		snprintf(s, sizeof(s), "SD: %lu KB/s in 32 KB reads, %lu.%lu ms a 512 byte read", 
			 (unsigned long)((uint64_t)n * 1000000 / 1024 / (t0 ? t0 : 1)),
			 (unsigned long)(t1 / 64 / 1000), (unsigned long)(t1 / 64 / 100 % 10));
		pt_add(s);
	}
	f_close(&f);
	free(b);
}

/* PSRAM reads checked for 5 s while the sound runs (interrupts, core 1
 * busy): a tone at no volume, so it makes the work but no beep */
static void psram_stress(uint32_t *w, uint32_t *r)
{
	char s[96];
	uint32_t bad = 0, bytes = 0, t0;
	int k;
	stop_all();
	memset(&tone, 0, sizeof(tone));
	tone_set(&tone, audio_rate(), 440, 660, 0);
	audio_set_source(tone_render, &tone);
	t0 = time_us_32();
	while (time_us_32() - t0 < 5000000) {
		for (k = 0; k < 4; ++k) {
			bad += pt_check(w, r, (uint32_t)k * 65536, 0x1234, NULL);
			bytes += 65536;
		}
		if (pt_esc())
			break;
	}
	t0 = time_us_32() - t0;
	audio_set_source(NULL, NULL);
	snprintf(s, sizeof(s), "With sound playing: %lu MB read in %lu s, %s", (unsigned long)(bytes >> 20),
		 (unsigned long)(t0 / 1000000), bad ? "ERRORS" : "no errors");
	if (bad) {
		char e[24];
		snprintf(e, sizeof(e), " (%lu words)", (unsigned long)bad);
		strncat(s, e, sizeof(s) - strlen(s) - 1);
	}
	pt_add(s);
}

static int psram_best_p, psram_best_s, psram_best_pads;	/* what the test found; p 0: safe only */

static void psram_test(void)
{
	uint32_t *w = malloc(4096), *r = malloc(4096);
	uint8_t id[8];
	char s[96];
	int pads, p, q, stop = 0, wbad = 0;
	int best_p = 0, best_s = 0, best_pads = 0, best_run = 0;

	{	/* memory, before anything is stopped */
		extern char __flash_binary_end;
		uint32_t fr, big, ps_used = psstore_used(), ps_ram = psstore_in_ram(), was_ps = xm_in_psram;
		heap_free(&fr, &big);
		pt_n = 0;
		snprintf(s, sizeof(s), "RAM: %lu KB free, largest %lu KB%s", (unsigned long)(fr / 1024),
			 (unsigned long)(big / 1024), playing >= 0 ? " (while playing)" : "");
		pt_add(s);
		snprintf(s, sizeof(s), "Flash: firmware %lu KB, module area %lu KB",
			 (unsigned long)(((uintptr_t)&__flash_binary_end - XIP_BASE) / 1024),
			 (unsigned long)(flashslot_max(FLASH_MODULE) / 1024));
		pt_add(s);
		snprintf(s, sizeof(s), "       SoundFont area %lu KB;  core 0 stack never used: %lu bytes",
			 (unsigned long)(flashslot_max(FLASH_FONT) / 1024), (unsigned long)stack_unused());
		pt_add(s);
		if (was_ps)
			snprintf(s, sizeof(s), "PSRAM: %s at boot; the XM/IT: %lu KB there, %lu KB in RAM", psram_state(),
				 (unsigned long)(ps_used / 1024), (unsigned long)(ps_ram / 1024));
		else
			snprintf(s, sizeof(s), "PSRAM: %s at boot", psram_state());
		pt_add(s);
	}
	stop_all();
	sd_speed(r);
	if (!w || !r || psram_init()) {
		pt_add(!w || !r ? "Not enough memory" : "No PIO room for it");
		goto show;
	}
	psram_id(id);
	snprintf(s, sizeof(s), "ID %02X %02X %02X %02X %02X %02X %02X %02X%s", id[0], id[1], id[2], id[3], id[4],
		 id[5], id[6], id[7], id[0] == 0x0d ? "  (AP Memory)" : id[0] == 0xff || id[0] == 0 ? "  (no answer?)" : "");
	pt_add(s);
	/* the reference: 256 KB written and checked the safe way */
	pt_draw("Testing...");
	psram_pads(0);
	psram_safe();
	for (q = 0; q < 4; ++q)
		pt_write(w, (uint32_t)q * 65536, 0x1234);
	for (q = 0; q < 4; ++q)
		if (pt_check(w, r, (uint32_t)q * 65536, 0x1234, NULL)) {
			pt_add("Even the safe 18.7 MHz fails now: not used");
			goto show;
		}
	/* writing at 75 MHz, checked the safe way */
	psram_tuned(5, 3);
	pt_write(w, 0x100000, 0x7777);
	psram_safe();
	wbad = pt_check(w, r, 0x100000, 0x7777, NULL) != 0;
	pt_add(wbad ? "Writes at 75 MHz: ERRORS" : "Writes at 75 MHz: OK");
	pt_add("Reads: MHz[one mark for each clock after the fall, 3 on]");
	for (pads = 0; pads < 2; ++pads) {
		int n = 0;
		psram_pads(pads);
		n = snprintf(s, sizeof(s), "%s", pads ? "fast pins:  " : "normal pins:");
		for (p = 4; p <= 7; ++p) {
			int run = 0, longest = 0, end = 0;
			uint32_t mhz10 = clock_get_hz(clk_sys) / 100000 / (uint32_t)p;
			n += snprintf(s + n, sizeof(s) - (size_t)n, " %lu[", (unsigned long)(mhz10 / 10));
			for (q = 3; q < p; ++q) {
				uint32_t bad = 0;
				int k;
				psram_tuned(p, q);
				for (k = 0; k < 4 && !bad; ++k)
					bad = pt_check(w, r, (uint32_t)k * 65536, 0x1234, NULL);
				n += snprintf(s + n, sizeof(s) - (size_t)n, "%c", bad ? 'x' : 'o');
				run = bad ? 0 : run + 1;
				if (run > longest) {
					longest = run;
					end = q;
				}
			}
			n += snprintf(s + n, sizeof(s) - (size_t)n, "]");
			/* the fastest with two or more in a row; the middle of them */
			if (!wbad && longest >= 2 && (!best_p || p < best_p || (p == best_p && longest > best_run))) {
				best_p = p;
				best_s = end - (longest - 1) / 2;
				best_pads = pads;
				best_run = longest;
			}
		}
		pt_add(s);
	}
	psram_best_p = best_p;
	psram_best_s = best_s;
	psram_best_pads = best_pads;
	if (!best_p) {
		pt_add("No faster timing with room either side: 18.7 MHz");
		psram_pads(0);
		psram_safe();
	} else {
		psram_pads(best_pads);
		psram_tuned(best_p, best_s);
		{
			uint32_t us;
			pt_check(w, r, 0, 0x1234, &us);
			snprintf(s, sizeof(s), "Chosen: %lu MHz, read %d clocks after the fall, %s pins: %lu KB/s",
				 (unsigned long)(psram_sck_hz() / 1000000), best_s, best_pads ? "fast" : "normal",
				 (unsigned long)(65536ull * 1000000 / 1024 / us));
			pt_add(s);
		}
	}
	psram_stress(w, r);
	{	/* all of it, so a smaller chip (addresses repeating) shows too */
		uint32_t a, bad = 0, first = 0, t0 = time_us_32(), salt = time_us_32();
		for (a = 0; a < PSRAM_SIZE && !stop; a += 4096) {
			pt_fill(w, a, salt);
			psram_write(a, w, 4096);
			if (!(a & 0x3ffff)) {
				snprintf(s, sizeof(s), "Writing all 8 MB... %lu KB  (Esc stops)", (unsigned long)(a / 1024));
				pt_draw(s);
				stop = pt_esc();
			}
		}
		for (a = 0; a < PSRAM_SIZE && !stop; a += 4096) {
			int k;
			psram_read(a, r, 4096);
			pt_fill(w, a, salt);
			for (k = 0; k < 1024; ++k)
				if (r[k] != w[k]) {
					if (!bad)
						first = a + (uint32_t)k * 4;
					bad++;
				}
			if (!(a & 0x3ffff)) {
				snprintf(s, sizeof(s), "Reading it back... %lu KB  (Esc stops)", (unsigned long)(a / 1024));
				pt_draw(s);
				stop = pt_esc();
			}
		}
		if (stop)
			snprintf(s, sizeof(s), "All 8 MB: stopped");
		else if (bad)
			snprintf(s, sizeof(s), "All 8 MB: %lu words bad, the first at %06lX", (unsigned long)bad,
				 (unsigned long)first);
		else
			snprintf(s, sizeof(s), "All 8 MB at %lu MHz: OK, %lu s", (unsigned long)(psram_sck_hz() / 1000000),
				 (unsigned long)((time_us_32() - t0) / 1000000));
		pt_add(s);
	}
show:
	free(w);
	free(r);
	drain_keys();
	pt_draw("Any key: back");
	for (;;) {
		int k, st;
		if (kbd_read(&k, &st) && st == KS_PRESSED)
			break;
		sleep_ms(20);
	}
	last_key_ms = now_ms();
}

/* ---- search, in the list ---- */

static int searching;		/* the search line is open */
static char search[48];		/* what it looks for */
static uint32_t cursor_ms;	/* when the cursor last moved (auto play), 0 none */
#define AUTO_MS 500

static int has_text(const char *name, const char *q)
{
	size_t n = strlen(q), i;
	if (!n)
		return 0;
	for (i = 0; name[i]; ++i)
		if (!strncasecmp(name + i, q, n))
			return 1;
	return 0;
}

/* the next (step 1) or previous (-1) match from sel, wrapping round;
 * from tells whether sel itself counts */
static void find_match(int step, int from)
{
	int k, i, n = 0, at = 0, found = -1;
	if (!search[0] || !nent) {
		strcpy(status, "Nothing to search for: S, type, Enter");
		return;
	}
	for (k = 0; k < nent; ++k) {
		i = (sel + (from ? 0 : step) + step * k + nent * 2) % nent;
		if (has_text(ent[i].name, search)) {
			found = i;
			break;
		}
	}
	if (found < 0) {
		snprintf(status, sizeof(status), "\"%s\": not found", search);
		return;
	}
	for (k = 0; k < nent; ++k)
		if (has_text(ent[k].name, search)) {
			n++;
			if (k == found)
				at = n;
		}
	sel = found;
	cursor_ms = now_ms() | 1;
	snprintf(status, sizeof(status), "\"%s\": match %d of %d  (N next, Shift+N back)", search, at, n);
}

static void key_search(int code)
{
	size_t n = strlen(search);
	if (code == KC_ESC) {
		searching = 0;
		status[0] = 0;
		return;
	}
	if (code == KC_ENTER) {
		searching = 0;
		find_match(1, 1);
		return;
	}
	if (code == KC_BS) {
		if (n)
			search[n - 1] = 0;
	} else if (code >= 32 && code < 127 && n + 1 < sizeof(search)) {
		search[n] = (char)code;
		search[n + 1] = 0;
	}
	snprintf(status, sizeof(status), "Search: %s_   (Enter find, Esc cancel)", search);
}

static void key(int code)
{
	int was = sel;
	if (help_on) {
		key_help(code);
		return;
	}
	if (searching && screen == S_LIST) {	/* letters are the search's, not keys */
		key_search(code);
		goto moved;
	}
	if (code == KC_F5) {
		help_on = 1;
		help_top = 0;
		return;
	}
	/* both screens */
	switch (code) {
	case '+': case '=': audio_set_volume(audio_volume() + 1); settings_touch(); return;
	case '-': case '_': audio_set_volume(audio_volume() - 1); settings_touch(); return;
	case 'M': loader_menu(); return;		/* Shift+M */
	case 'R': restart(); return;			/* Shift+R */
	case 'O': power_off(); return;			/* Shift+O */
	case 'F': ftp_mode(); ctrl_down = 0; return;	/* Shift+F */
#if SIMIMOD_BT
	case 'B': if (!bt_screen) { bt_screen = 1; return; } break;	/* Shift+B */
#endif
	}
#if SIMIMOD_BT
	if (bt_screen) {
		key_bt(code);
		return;
	}
#endif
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
	case 'n': case 'N':	/* Ctrl+N: a new module; N, Shift+N: the next, previous match */
		if (ctrl_down) {
			edit_run(NULL);
			ctrl_down = 0;
		} else {
			find_match(code == 'N' ? -1 : 1, 0);
		}
		break;
	case '0': case ' ': start_tone(0); break;
	case '1': case '2': case '3': case '4': start_tone(code); break;
	case 'T':	/* Shift+T: the PSRAM test */
		psram_test();
		break;
	case 'a': case 'A':	/* auto play on / off */
		autoplay = !autoplay;
		strcpy(status, autoplay ? "Auto play on: what the cursor stops on plays" : "Auto play off");
		settings_touch();
		break;
	case 's': case 'S':
		searching = 1;
		search[0] = 0;
		strcpy(status, "Search: _   (Enter find, Esc cancel)");
		break;
	}
moved:
	if (sel != was)
		cursor_ms = now_ms() | 1;
	if (sel < top)
		top = sel;
	if (sel >= top + LIST_N)
		top = sel - LIST_N + 1;
}

int main(void)
{
	uint32_t last_draw = 0;

	stack_paint();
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
	psram_ok = psram_boot() == 0;	/* the 8 MB on the mainboard, if it answers */
	load_dir();
	{
		uint32_t fr, big;
		heap_free(&fr, &big);
		snprintf(status, sizeof(status), "Largest file that fits in RAM: %lu KB", (unsigned long)(big / 1024));
	}
	battery = kbd_battery();
	last_battery_ms = now_ms();
	last_key_ms = now_ms();
#if SIMIMOD_BT
	bt_progress = bt_step_shown;
	present_poll = bt_poll_streaming;	/* the sound keeps going while the screen is sent */
	if (watchdog_hw->scratch[2] == BT_WD_MAGIC) {
		static const char *const steps[] = { "", "reading the keys", "radio chip driver", "", "BTstack set-up",
						     "Bluetooth firmware", "waiting for the chip" };
		uint32_t k = watchdog_hw->scratch[3];
		watchdog_hw->scratch[2] = 0;
		if (k >= 100)
			snprintf(status, sizeof(status), "Bluetooth hung last time at step %lu.%lu; not started",
				 (unsigned long)(k / 100), (unsigned long)(k % 100));
		else
			snprintf(status, sizeof(status), "Bluetooth hung last time at step %lu (%s); not started",
				 (unsigned long)k, k < ZW_COUNT(steps) ? steps[k] : "?");
		bt_auto = 0;
		settings_touch();
	} else if (bt_auto && card_ok) {
		bt_start(NULL, 1);	/* the headphones used last time */
	}
#endif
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
			} else if (play_type == T_STR) {
				strm_info_t si;
				strm_info(&si);
				ended = si.ended;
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
		/* the card into the stream's ring (also while paused: it just fills) */
		if (playing >= 0 && play_type == T_STR)
			strmio_feed();
		/* auto play: the file the cursor stopped on */
		if (autoplay && cursor_ms && screen == S_LIST && (int32_t)(t - cursor_ms) >= AUTO_MS) {
			cursor_ms = 0;
			if (nent && sel != playing) {
				if (playable(ent[sel].type)) {
					no_copy = 1;
					play_entry(sel);
					no_copy = 0;
				} else if (playing >= 0) {
					stop_all();
					status[0] = 0;
				}
				dirty = 1;
			}
		}
#if SIMIMOD_BT
		if (bt_watch())
			dirty = 1;
		if (bt_screen && t - last_draw >= 250)
			dirty = 1;
#endif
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
		sleep_ms((playing >= 0 && play_type == T_STR)
#if SIMIMOD_BT
			 || bt_state() != BT_OFF	/* BTstack runs from here: often */
#endif
			 ? 2 : 10);
	}
}
