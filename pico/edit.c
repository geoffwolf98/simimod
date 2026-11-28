/*
 * simimod - the module editor (see edit.h)
 *
 * Three screens: the pattern (a tracker grid), the song order and the
 * samples, with F5 for the keys.  The module is edited in place in its
 * .MOD form (src/modedit.c), so what plays is what will be saved.
 * Licence: 0BSD (see COPYING).
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "zw.h"
#include "ff.h"
#include "kbd.h"
#include "lcd.h"
#include "audio.h"
#include "store.h"
#include "modplay.h"
#include "modedit.h"
#include "ui.h"
#include "edit.h"

enum { E_PAT, E_ORD, E_SMP, E_HELP };

static mod_t m;
static uint8_t *mbuf;
static char path[300];
static int scr, back_scr;
static int pos, row, chan, col, chan_off, octave = 2, smp = 1;
static int ord_sel, smp_sel = 1;
static int playing, follow, modified, ctrl;
static uint8_t *clip;		/* a copied pattern */
static int dw, nw;		/* widths of a digit and of a note, small font */
static char msg[96];

#define RH 13			/* pattern row height */
#define GRID_Y (TOP_H + 40)
#define GRID_ROWS 13

/* ---- small helpers ---- */

static int cur_pat(void) { return mod_order(&m, pos); }

static void stop_play(void)
{
	audio_set_source(NULL, NULL);
	playing = 0;
}

static void start_play(void)
{
	audio_set_source(NULL, NULL);
	if (modplay_open(m.buf, m.len, audio_rate()) < 0) {
		strcpy(msg, "It does not play (micromod refused it)");
		return;
	}
	modplay_set_position(pos);
	playing = 1;
	follow = 1;
	audio_set_source(modplay_render, NULL);
}

static void preview(int note)
{
	if (playing || note < 0)
		return;
	audio_set_source(NULL, NULL);
	modprev_start(&m, smp, note, audio_rate());
	audio_set_source(modprev_render, &m);
}

static void hex2(char *o, int v) { snprintf(o, 3, "%02X", v & 255); }

static void name_of(char *out, size_t n)
{
	const char *s = strrchr(path, '/');
	snprintf(out, n, "%s", s ? s + 1 : path);
}

/* ---- drawing ---- */

static void head(const char *what)
{
	char s[160], nm[96];
	gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, 0, SCREEN_W, TOP_H, BLACK);
	name_of(nm, sizeof(nm));
	snprintf(s, sizeof(s), "%s%s  %s", modified ? "*" : "", nm[0] ? nm : "(new)", what);
	txt_fit(4, 13, FONT_SMALLL, s, SCREEN_W - 50, WHITE);
	if (playing)
		txt_right(SCREEN_W - 4, 13, FONT_SMALLL, "PLAY", WHITE);
}

static void foot(const char *l1, const char *l2)
{
	gfx_hline(fb, SCREEN_STRIDE, SCREEN_H, 0, SCREEN_H - 48, SCREEN_W, BLACK);
	txt_fit(4, SCREEN_H - 36, FONT_SMALLL, msg[0] ? msg : status, SCREEN_W - 8, BLACK);
	txt_fit(4, SCREEN_H - 20, FONT_SMALLL, l1, SCREEN_W - 8, BLACK);
	txt_fit(4, SCREEN_H - 5, FONT_SMALLL, l2, SCREEN_W - 8, BLACK);
}

static int cell_w(void) { return nw + 3 + 2 * dw + 3 + 3 * dw + 6; }
static int vis_ch(void)
{
	int v = (SCREEN_W - 20) / cell_w();
	return v > m.ch ? m.ch : v < 1 ? 1 : v;
}

static void draw_pat(void)
{
	char s[160], t[8];
	int r, c, prow = row, ppos = pos, x0 = 20, cw = cell_w(), vis = vis_ch(), y;
	mod_cell_t cell;
	char sn[23];

	if (playing && follow) {	/* show where it plays */
		modplay_info_t mi;
		modplay_info(&mi);
		ppos = mi.seq_pos;
		prow = mi.row;
	}
	head("pattern");
	snprintf(s, sizeof(s), "Pos %02d/%02d  Pat %02d  Oct %d  Smp %02d %s", ppos, mod_song_len(&m) - 1,
		 mod_order(&m, ppos), octave, smp, mod_sample_name(&m, smp, sn));
	txt_fit(4, TOP_H + 14, FONT_SMALLL, s, SCREEN_W - 8, BLACK);
	for (c = 0; c < vis; ++c) {
		snprintf(s, sizeof(s), "Ch %d", chan_off + c + 1);
		txt(x0 + c * cw, TOP_H + 32, FONT_SMALLL, s, chan_off + c == chan ? BLACK : BLACK);
	}
	for (r = 0; r < GRID_ROWS; ++r) {
		int rr = prow - GRID_ROWS / 2 + r, base;
		int here = rr == prow;
		if (rr < 0 || rr >= MOD_ROWS)
			continue;
		y = GRID_Y + r * RH;
		base = y + 10;
		if (here)
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, y, SCREEN_W, RH, BLACK);
		else if (rr % 4 == 0)	/* every beat shaded, as trackers do */
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, y, SCREEN_W, RH, SHADE);
		hex2(t, rr);
		txt(2, base, FONT_SMALLL, t, here ? WHITE : (rr % 16 ? BLACK : BLACK));
		for (c = 0; c < vis; ++c) {
			int ch = chan_off + c, x = x0 + c * cw, f;
			int fx[6];
			char fld[6][4];
			mod_get(&m, mod_order(&m, ppos), rr, ch, &cell);
			mod_note_name(cell.note, fld[0]);
			snprintf(fld[1], 4, "%X", cell.sample >> 4);
			snprintf(fld[2], 4, "%X", cell.sample & 15);
			snprintf(fld[3], 4, "%X", cell.fx);
			snprintf(fld[4], 4, "%X", cell.param >> 4);
			snprintf(fld[5], 4, "%X", cell.param & 15);
			if (!cell.sample)
				strcpy(fld[1], "."), strcpy(fld[2], ".");
			if (!cell.fx && !cell.param)
				strcpy(fld[3], "."), strcpy(fld[4], "."), strcpy(fld[5], ".");
			fx[0] = x;
			fx[1] = x + nw + 3;
			fx[2] = fx[1] + dw;
			fx[3] = fx[2] + dw + 3;
			fx[4] = fx[3] + dw;
			fx[5] = fx[4] + dw;
			for (f = 0; f < 6; ++f) {
				int on_cur = here && !(playing && follow) && ch == chan && f == col;
				int colr = here ? WHITE : BLACK;
				if (on_cur) {
					int w = f == 0 ? nw : dw;
					gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, fx[f] - 1, y, w + 2, RH, WHITE);
					colr = BLACK;
				}
				txt(fx[f], base, FONT_SMALLL, fld[f], colr);
			}
		}
	}
	foot("Notes: Z-M, Q-P rows  F1/F2 octave  F3/F4 sample  Space play",
	     "Ctrl+O order  Ctrl+I samples  Ctrl+S save  F5 keys  Esc leave");
}

static void draw_ord(void)
{
	char s[160], t[21];
	int i, n = mod_song_len(&m), top = ord_sel - 6;
	head("song order");
	snprintf(s, sizeof(s), "\"%s\"  %d positions, %d patterns, %lu KB", mod_title(&m, t), n, m.npat,
		 (unsigned long)(m.len / 1024));
	txt_fit(4, TOP_H + 14, FONT_SMALLL, s, SCREEN_W - 8, BLACK);
	if (top < 0)
		top = 0;
	for (i = 0; i < 14 && top + i < n; ++i) {
		int p = top + i, y = TOP_H + 22 + i * RH, colr = BLACK;
		if (p == ord_sel) {
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, y, SCREEN_W, RH, BLACK);
			colr = WHITE;
		}
		snprintf(s, sizeof(s), "Position %3d    pattern %3d", p, mod_order(&m, p));
		txt(8, y + 10, FONT_SMALLL, s, colr);
	}
	foot("Left/Right pattern (past the last: a new one)  Ins add  Del remove",
	     "Enter edit it  T title  Space play  Ctrl+P pattern  Ctrl+I samples");
}

static void draw_smp(void)
{
	char s[160], nm[23];
	int i, top = smp_sel - 7;
	head("samples");
	snprintf(s, sizeof(s), "Writing notes with sample %02d", smp);
	txt(4, TOP_H + 14, FONT_SMALLL, s, BLACK);
	if (top < 1)
		top = 1;
	if (top > MOD_SLOTS - 13)
		top = MOD_SLOTS - 13;
	for (i = 0; i < 14 && top + i <= MOD_SLOTS; ++i) {
		int sl = top + i, y = TOP_H + 22 + i * RH, colr = BLACK;
		uint32_t ls, ll;
		mod_sample_loop(&m, sl, &ls, &ll);
		if (sl == smp_sel) {
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 0, y, SCREEN_W, RH, BLACK);
			colr = WHITE;
		}
		snprintf(s, sizeof(s), "%02d %s", sl, mod_sample_name(&m, sl, nm));
		txt_fit(4, y + 10, FONT_SMALLL, s, 170, colr);
		snprintf(s, sizeof(s), "%6lu  v%2d %s", (unsigned long)mod_sample_len(&m, sl), mod_sample_volume(&m, sl),
			 ll ? "loop" : "");
		txt_right(SCREEN_W - 4, y + 10, FONT_SMALLL, s, colr);
	}
	foot("1 sine 2 square 3 saw 4 triangle 5 pulse 6 noise  Left/Right volume",
	     "Enter use it  R rename  Del clear  Ctrl+P pattern  Ctrl+O order");
}

static void draw_help(void)
{
	static const char *const lines[] = {
		"Pattern keys",
		"Arrows move, PgUp/PgDn 16 rows, Tab next channel",
		"Note: Z S X D C V G B H N J M (octave), Q 2 W 3 E R 5 T ...",
		"Sample and effect columns: 0-9 A-F",
		"Del clear  Ins insert row  Backspace delete row",
		"F1/F2 octave  F3/F4 sample  Enter hear the note",
		"Ctrl+Up/Down previous/next position",
		"Ctrl+C copy pattern  Ctrl+V paste it",
		"Space play from this position / stop",
		"Ctrl+S save  Ctrl+O order  Ctrl+I samples",
		"Esc leave (asks if not saved)",
		"",
		"Effects: 0 arpeggio 1/2 slide 3 to note 4 vibrato",
		"A volume slide B jump C volume D break F speed",
	};
	int i;
	head("keys");
	for (i = 0; i < (int)ZW_COUNT(lines); ++i)
		txt_fit(6, TOP_H + 16 + i * 15, FONT_SMALLL, lines[i], SCREEN_W - 12, BLACK);
	foot("", "Any key: back");
}

static void edraw(void)
{
	memset(fb, 0, SCREEN_STRIDE * SCREEN_H);
	ov_clear();
	switch (scr) {
	case E_PAT: draw_pat(); break;
	case E_ORD: draw_ord(); break;
	case E_SMP: draw_smp(); break;
	default: draw_help(); break;
	}
	lcd_present(fb);
}

/* ---- prompts ---- */

int edit_line(const char *prompt, char *buf, int max)
{
	int len = (int)strlen(buf), cur = len, code, st, res = -1;
	drain_keys();
	while (res < 0) {
		char s[200];
		int y = SCREEN_H / 2 - 30, cx;
		gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 10, y, SCREEN_W - 20, 60, WHITE);
		gfx_rect(fb, SCREEN_STRIDE, SCREEN_H, 10, y, SCREEN_W - 20, 60, BLACK);
		txt_fit(16, y + 16, FONT_SMALLL, prompt, SCREEN_W - 32, BLACK);
		txt_fit(16, y + 36, FONT_TEXTL, buf, SCREEN_W - 32, BLACK);
		snprintf(s, sizeof(s), "%.*s", cur, buf);
		cx = 16 + font_width(FONT_TEXTL, s, strlen(s));
		if (cx < SCREEN_W - 16)
			gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, cx, y + 24, 2, 16, BLACK);
		txt(16, y + 54, FONT_SMALLL, "Enter OK   Esc cancel", BLACK);
		lcd_present(fb);
		while (!kbd_read(&code, &st))
			sleep_ms(10);
		last_key_ms = now_ms();
		if (st != KS_PRESSED && st != KS_HOLD)
			continue;
		if (code == KC_ENTER)
			res = 1;
		else if (code == KC_ESC)
			res = 0;
		else if (code == KC_LEFT && cur > 0)
			cur--;
		else if (code == KC_RIGHT && cur < len)
			cur++;
		else if (code == KC_HOME)
			cur = 0;
		else if (code == KC_END)
			cur = len;
		else if (code == KC_BS && cur > 0) {
			memmove(buf + cur - 1, buf + cur, (size_t)(len - cur + 1));
			cur--;
			len--;
		} else if (code == KC_DEL && cur < len) {
			memmove(buf + cur, buf + cur + 1, (size_t)(len - cur));
			len--;
		} else if (code >= 32 && code < 127 && len < max - 1) {
			memmove(buf + cur + 1, buf + cur, (size_t)(len - cur + 1));
			buf[cur++] = (char)code;
			len++;
		}
	}
	drain_keys();
	return res;
}

/* Enter yes, Esc no */
static int confirm(const char *q)
{
	char none[2] = "";
	(void)none;
	for (;;) {
		int code, st, y = SCREEN_H / 2 - 22;
		gfx_fill(fb, SCREEN_STRIDE, SCREEN_H, 10, y, SCREEN_W - 20, 44, WHITE);
		gfx_rect(fb, SCREEN_STRIDE, SCREEN_H, 10, y, SCREEN_W - 20, 44, BLACK);
		txt_fit(16, y + 18, FONT_SMALLL, q, SCREEN_W - 32, BLACK);
		txt(16, y + 36, FONT_SMALLL, "Enter yes   Esc no", BLACK);
		lcd_present(fb);
		while (!kbd_read(&code, &st))
			sleep_ms(10);
		last_key_ms = now_ms();
		if (st != KS_PRESSED)
			continue;
		if (code == KC_ENTER)
			return 1;
		if (code == KC_ESC)
			return 0;
	}
}

/* ---- saving ---- */

static int save(void)
{
	if (!path[0]) {
		char nm[64] = "";
		size_t l;
		if (!edit_line("Name for the new module:", nm, 50) || !nm[0])
			return -1;
		l = strlen(nm);
		snprintf(path, sizeof(path), "%s/%s%s", dir, nm, l > 4 && !strcasecmp(nm + l - 4, ".mod") ? "" : ".mod");
		if (f_stat(path, NULL) == FR_OK && !confirm("That file is there already. Write over it?")) {
			path[0] = 0;
			return -1;
		}
	}
	if (store_write(path, m.buf, m.len) != ZW_OK) {
		strcpy(msg, "Could not save (card full?)");
		return -1;
	}
	modified = 0;
	snprintf(msg, sizeof(msg), "Saved, %lu bytes", (unsigned long)m.len);
	return 0;
}

/* ---- editing ---- */

static const char lower_keys[] = "zsxdcvgbhnjm,l.;/";	/* C .. E of the next octave */
static const char upper_keys[] = "q2w3er5t6y7ui9o0p";

static int key_note(int code)
{
	const char *p;
	int semi = -1, n;
	if (code < 32 || code > 126)
		return -1;
	if ((p = strchr(lower_keys, code)))
		semi = (int)(p - lower_keys);
	else if ((p = strchr(upper_keys, code)))
		semi = (int)(p - upper_keys) + 12;
	if (semi < 0)
		return -1;
	n = (octave - 1) * 12 + semi;
	return n >= MOD_NOTES ? -2 : n;
}

static int hexval(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static void down(void)
{
	if (row < MOD_ROWS - 1)
		row++;
}

/* a row in this channel: insert (dir 1) or delete (dir -1) at the cursor */
static void shift_rows(int dirn)
{
	mod_cell_t c, blank = { -1, 0, 0, 0 };
	int r, p = cur_pat();
	if (dirn > 0) {
		for (r = MOD_ROWS - 1; r > row; --r) {
			mod_get(&m, p, r - 1, chan, &c);
			mod_put(&m, p, r, chan, &c);
		}
		mod_put(&m, p, row, chan, &blank);
	} else {
		for (r = row; r < MOD_ROWS - 1; ++r) {
			mod_get(&m, p, r + 1, chan, &c);
			mod_put(&m, p, r, chan, &c);
		}
		mod_put(&m, p, MOD_ROWS - 1, chan, &blank);
	}
	modified = 1;
}

static uint32_t pat_bytes(void) { return (uint32_t)MOD_ROWS * (uint32_t)m.ch * 4; }

static void key_pat(int code)
{
	mod_cell_t c;
	int n, h, p = cur_pat();
	if (ctrl) {
		switch (code) {
		case KC_UP: if (pos > 0) pos--; break;
		case KC_DOWN: if (pos < mod_song_len(&m) - 1) pos++; break;
		case 'c': case 'C':
			if (!clip)
				clip = malloc(pat_bytes());
			if (clip) {
				memcpy(clip, m.buf + MOD_HDR + (uint32_t)p * pat_bytes(), pat_bytes());
				snprintf(msg, sizeof(msg), "Pattern %d copied", p);
			}
			break;
		case 'v': case 'V':
			if (clip) {
				memcpy(m.buf + MOD_HDR + (uint32_t)p * pat_bytes(), clip, pat_bytes());
				modified = 1;
				snprintf(msg, sizeof(msg), "Pasted into pattern %d", p);
			}
			break;
		}
		return;
	}
	follow = 0;	/* moving the cursor: stop following the player */
	switch (code) {
	case KC_UP: if (row > 0) row--; return;
	case KC_DOWN: down(); return;
	case KC_PGUP: row = row > 16 ? row - 16 : 0; return;
	case KC_PGDN: row = row + 16 < MOD_ROWS ? row + 16 : MOD_ROWS - 1; return;
	case KC_HOME: row = 0; return;
	case KC_END: row = MOD_ROWS - 1; return;
	case KC_LEFT:
		if (col > 0)
			col--;
		else if (chan > 0)
			chan--, col = 5;
		break;
	case KC_RIGHT:
		if (col < 5)
			col++;
		else if (chan < m.ch - 1)
			chan++, col = 0;
		break;
	case KC_TAB: chan = (chan + 1) % m.ch; break;
	case KC_F1: if (octave > 1) octave--; return;
	case KC_F1 + 1: if (octave < 3) octave++; return;
	case KC_F1 + 2: if (smp > 1) smp--; return;
	case KC_F1 + 3: if (smp < MOD_SLOTS) smp++; return;
	case KC_INS: shift_rows(1); return;
	case KC_BS: shift_rows(-1); return;
	case KC_ENTER:
		mod_get(&m, p, row, chan, &c);
		if (c.note >= 0) {
			int keep = smp;
			if (c.sample)
				smp = c.sample;
			preview(c.note);
			smp = keep;
		}
		return;
	case KC_DEL:
		mod_get(&m, p, row, chan, &c);
		if (col == 0)
			c.note = -1, c.sample = 0;
		else if (col <= 2)
			c.sample = 0;
		else
			c.fx = 0, c.param = 0;
		mod_put(&m, p, row, chan, &c);
		modified = 1;
		down();
		return;
	}
	/* keep the cursor's channel on the screen */
	if (chan < chan_off)
		chan_off = chan;
	if (chan >= chan_off + vis_ch())
		chan_off = chan - vis_ch() + 1;
	if (col == 0) {
		n = key_note(code);
		if (n == -2) {
			strcpy(msg, "Above B-3: ProTracker has three octaves");
			return;
		}
		if (n < 0)
			return;
		mod_get(&m, p, row, chan, &c);
		c.note = n;
		c.sample = smp;
		mod_put(&m, p, row, chan, &c);
		modified = 1;
		preview(n);
		down();
		return;
	}
	h = hexval(code);
	if (h < 0)
		return;
	mod_get(&m, p, row, chan, &c);
	switch (col) {
	case 1: c.sample = ((h & 1) << 4) | (c.sample & 15); break;
	case 2: c.sample = (c.sample & 0xf0) | h; break;
	case 3: c.fx = h; break;
	case 4: c.param = (h << 4) | (c.param & 15); break;
	case 5: c.param = (c.param & 0xf0) | h; break;
	}
	if (c.sample > MOD_SLOTS)
		c.sample = MOD_SLOTS;
	mod_put(&m, p, row, chan, &c);
	modified = 1;
	down();
}

static void key_ord(int code)
{
	int n = mod_song_len(&m), r = 0;
	switch (code) {
	case KC_UP: if (ord_sel > 0) ord_sel--; return;
	case KC_DOWN: if (ord_sel < n - 1) ord_sel++; return;
	case KC_PGUP: ord_sel = ord_sel > 10 ? ord_sel - 10 : 0; return;
	case KC_PGDN: ord_sel = ord_sel + 10 < n ? ord_sel + 10 : n - 1; return;
	case KC_ENTER:
		pos = ord_sel;
		row = 0;
		scr = E_PAT;
		return;
	case 't': case 'T': {
		char t[21];
		mod_title(&m, t);
		if (edit_line("Song title (20 letters):", t, 21)) {
			mod_set_title(&m, t);
			modified = 1;
		}
		return;
	}
	}
	if (code != KC_LEFT && code != KC_RIGHT && code != KC_INS && code != KC_DEL)
		return;
	stop_play();	/* these can move the data */
	if (code == KC_LEFT && mod_order(&m, ord_sel) > 0)
		r = mod_set_order(&m, ord_sel, mod_order(&m, ord_sel) - 1);
	else if (code == KC_RIGHT)
		r = mod_set_order(&m, ord_sel, mod_order(&m, ord_sel) + 1);
	else if (code == KC_INS)
		r = mod_insert_pos(&m, ord_sel + 1, mod_order(&m, ord_sel)), ord_sel += r ? 0 : 1;
	else if (code == KC_DEL)
		r = mod_delete_pos(&m, ord_sel);
	if (r)
		strcpy(msg, code == KC_DEL ? "The song needs one position" : "No room (memory) or 128 used");
	else
		modified = 1;
	if (ord_sel >= mod_song_len(&m))
		ord_sel = mod_song_len(&m) - 1;
	if (pos >= mod_song_len(&m))
		pos = mod_song_len(&m) - 1;
}

static void key_smp(int code)
{
	if (code >= '1' && code <= '6') {
		int kind = code - '1';
		uint32_t len = kind == 5 ? 4096 : 32;
		int8_t *w = malloc(len);
		if (!w)
			return;
		mod_waveform(kind, w, len);
		stop_play();
		if (mod_set_sample(&m, smp_sel, w, len, 48, 0, kind == 5 ? 0 : len) == 0) {
			mod_set_sample_name(&m, smp_sel, mod_wave_names[kind]);
			modified = 1;
		} else {
			strcpy(msg, "No room");
		}
		free(w);
		return;
	}
	switch (code) {
	case KC_UP: if (smp_sel > 1) smp_sel--; break;
	case KC_DOWN: if (smp_sel < MOD_SLOTS) smp_sel++; break;
	case KC_PGUP: smp_sel = smp_sel > 10 ? smp_sel - 10 : 1; break;
	case KC_PGDN: smp_sel = smp_sel + 10 <= MOD_SLOTS ? smp_sel + 10 : MOD_SLOTS; break;
	case KC_LEFT: mod_set_sample_volume(&m, smp_sel, mod_sample_volume(&m, smp_sel) - 4); modified = 1; break;
	case KC_RIGHT: mod_set_sample_volume(&m, smp_sel, mod_sample_volume(&m, smp_sel) + 4); modified = 1; break;
	case KC_ENTER:
		smp = smp_sel;
		preview(12);	/* C-2 */
		snprintf(msg, sizeof(msg), "Notes now use sample %02d", smp);
		break;
	case 'r': case 'R': {
		char nm[23];
		mod_sample_name(&m, smp_sel, nm);
		if (edit_line("Sample name (22 letters):", nm, 23)) {
			mod_set_sample_name(&m, smp_sel, nm);
			modified = 1;
		}
		break;
	}
	case KC_DEL:
		stop_play();
		mod_set_sample(&m, smp_sel, NULL, 0, 0, 0, 0);
		mod_set_sample_name(&m, smp_sel, "");
		modified = 1;
		break;
	}
}

/* ---- the loop ---- */

void edit_run(const char *p)
{
	uint32_t fr, big, cap, last_draw = 0;
	int code, st, leave = 0;
	uint8_t *file = NULL;
	uint32_t flen = 0;

	stop_all();
	scr = E_PAT;
	pos = row = chan = col = chan_off = 0;
	ord_sel = 0;
	smp = smp_sel = 1;
	playing = follow = modified = ctrl = 0;
	msg[0] = 0;
	dw = font_width(FONT_SMALLL, "0", 1) + 1;
	nw = font_width(FONT_SMALLL, "G#3", 3) + 1;
	path[0] = 0;
	if (p) {
		snprintf(path, sizeof(path), "%s", p);
		if (store_read_alloc(path, 448u * 1024u, &file, &flen) != ZW_OK) {
			strcpy(status, "Cannot edit it: too big for memory (it plays from flash)");
			return;
		}
	}
	/* room to grow: what memory allows, keeping 24 KB for the rest */
	heap_free(&fr, &big);
	cap = flen + (big > 24 * 1024 ? big - 24 * 1024 : 0);
	if (cap > flen + 256 * 1024)
		cap = flen + 256 * 1024;
	if (cap < 8192)
		cap = 8192;
	mbuf = file ? realloc(file, cap) : malloc(cap);
	if (!mbuf) {
		mbuf = file;
		cap = flen;
	}
	if (!mbuf || (p ? mod_open(&m, mbuf, flen, cap) : mod_new(&m, mbuf, cap))) {
		free(mbuf);
		mbuf = NULL;
		strcpy(status, p ? "Not a module the editor knows" : "No memory for a new module");
		return;
	}
	if (!p)
		modified = 1;
	drain_keys();
	last_key_ms = now_ms();
	while (!leave) {
		uint32_t t = now_ms();
		int dirty = 0;
		while (kbd_read(&code, &st)) {
			last_key_ms = t;
			if (code == KC_CTRL) {
				ctrl = st == KS_PRESSED || st == KS_HOLD;
				continue;
			}
			if (st != KS_PRESSED && !(st == KS_HOLD && (code == KC_UP || code == KC_DOWN || code == KC_LEFT ||
								 code == KC_RIGHT || code == KC_PGUP || code == KC_PGDN)))
				continue;
			dirty = 1;
			if (code != KC_F5 || scr != E_HELP)
				msg[0] = 0;
			if (scr == E_HELP) {	/* any key back */
				scr = back_scr;
				continue;
			}
			if (code == KC_F5) {
				back_scr = scr;
				scr = E_HELP;
				continue;
			}
			if (code == KC_ESC) {
				if (!modified || confirm("Not saved. Leave without saving?"))
					leave = 1;
				continue;
			}
			if (code == ' ') {
				if (playing)
					stop_play();
				else
					start_play();
				continue;
			}
			if (ctrl && (code == 's' || code == 'S')) {
				stop_play();
				save();
				continue;
			}
			if (ctrl && (code == 'o' || code == 'O')) {
				ord_sel = pos;
				scr = E_ORD;
				continue;
			}
			if (ctrl && (code == 'i' || code == 'I')) {
				smp_sel = smp;
				scr = E_SMP;
				continue;
			}
			if (ctrl && (code == 'p' || code == 'P')) {
				scr = E_PAT;
				continue;
			}
			if (scr == E_PAT)
				key_pat(code);
			else if (scr == E_ORD)
				key_ord(code);
			else
				key_smp(code);
		}
		/* idle: switch off, keeping unsaved work in NAME.autosave.mod */
		if (playing) {
			last_key_ms = t;
		} else if ((int32_t)(t - last_key_ms) < 0) {
			/* set during this pass (a prompt): newer than t, leave it */
		} else if (t - last_key_ms >= OFF_MS) {
			if (modified) {
				char nm[96], ap[300];
				name_of(nm, sizeof(nm));
				snprintf(ap, sizeof(ap), "%s/%s.autosave.mod", dir, nm[0] ? nm : "new");
				store_write(ap, m.buf, m.len);
			}
			power_off();
			last_key_ms = now_ms();
		} else if (t - last_key_ms >= OFF_MS - OFF_WARN_MS) {
			snprintf(msg, sizeof(msg), "Switching off in %lu s (press a key)",
				 (unsigned long)((OFF_MS - (t - last_key_ms) + 999) / 1000));
			dirty = 1;
		}
		if (dirty || (playing && t - last_draw >= 60) || t - last_draw >= 1000) {
			edraw();
			last_draw = t;
		}
		sleep_ms(5);
	}
	stop_play();
	modprev_stop();
	free(mbuf);
	mbuf = NULL;
	free(clip);
	clip = NULL;
	status[0] = 0;
	load_dir();	/* a new file may be there */
}
