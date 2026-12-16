/*
 * simimod - .S3M, .XM and .IT playback through libxmp-lite (see xmplay.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include <stdlib.h>
#include "zw.h"
#include "xmplay.h"
#include "xmp.h"

#define XM_VOICES 64	/* mixer voices (IT new-note actions use spares) */

static xmp_context ctx;
static int started;
static volatile int blend = 25;
static int blend_set = -1;
static struct xmp_frame_info fi;	/* static: it is big (core 1 stack) */
static const int16_t *fbuf;		/* the rest of the last frame */
static int have;			/* frames left in it */
static volatile int cur_pos, cur_row, cur_rows, cur_voices, cur_ended;
static volatile uint32_t cur_ms;
static uint32_t len_ms;
static int seq_len, nchan;
static char title[64], format[40];

static void copy_trim(char *d, const char *s, size_t n)
{
	size_t k;
	strncpy(d, s ? s : "", n - 1);
	d[n - 1] = 0;
	k = strlen(d);
	while (k > 0 && d[k - 1] == ' ')
		d[--k] = 0;
}

void xmplay_close(void)
{
	if (!ctx)
		return;
	if (started)
		xmp_end_player(ctx);
	xmp_free_context(ctx);	/* releases the module too */
	ctx = NULL;
	started = 0;
}

/* after loading: start the player, note what the screen shows */
static int start(int r, uint32_t rate)
{
	struct xmp_module_info mi;

	if (r < 0) {
		xmp_free_context(ctx);
		ctx = NULL;
		/* a loader that fails part way (XMP_ERROR_LOAD) has most often run
		 * out of memory: libxmp's loaders do not tell the two apart */
		return r == -XMP_ERROR_SYSTEM ? ZW_ENOMEM : r == -XMP_ERROR_LOAD ? ZW_EIO : ZW_EFORMAT;
	}
	xmp_set_player(ctx, XMP_PLAYER_VOICES, XM_VOICES);
	if (xmp_start_player(ctx, (int)rate, 0) < 0) {
		xmp_free_context(ctx);
		ctx = NULL;
		return ZW_ENOMEM;
	}
	started = 1;
	xmp_set_player(ctx, XMP_PLAYER_INTERP, XMP_INTERP_LINEAR);
	blend_set = -1;
	xmp_get_module_info(ctx, &mi);
	copy_trim(title, mi.mod->name, sizeof(title));
	copy_trim(format, mi.mod->type, sizeof(format));
	seq_len = mi.mod->len;
	nchan = mi.mod->chn;
	xmp_get_frame_info(ctx, &fi);
	len_ms = (uint32_t)fi.total_time;
	cur_pos = 0;
	cur_row = 0;
	cur_rows = fi.num_rows;
	cur_voices = 0;
	cur_ended = 0;
	cur_ms = 0;
	have = 0;
	return ZW_OK;
}

static int create(void)
{
	xmplay_close();
	ctx = xmp_create_context();
	if (!ctx)
		return ZW_ENOMEM;
	xmp_set_player(ctx, XMP_PLAYER_DEFPAN, 100);
	return ZW_OK;
}

int xmplay_open(const uint8_t *data, uint32_t len, uint32_t rate)
{
	if (create())
		return ZW_ENOMEM;
	return start(xmp_load_module_from_memory(ctx, data, (long)len), rate);
}

int xmplay_open_cb(void *priv, const xmplay_io_t *io, uint32_t rate)
{
	struct xmp_callbacks cb;
	if (create())
		return ZW_ENOMEM;
	cb.read_func = io->read;
	cb.seek_func = io->seek;
	cb.tell_func = io->tell;
	cb.close_func = NULL;
	return start(xmp_load_module_from_callbacks(ctx, priv, cb), rate);
}

#ifdef SIMIMOD_PICO	/* from RAM on the PicoCalc: the flash is busy with samples */
__attribute__((section(".time_critical.xmplay"), noinline))
#endif
void xmplay_render(void *c, int16_t *lr, int frames)
{
	int b = blend;
	(void)c;
	if (!ctx) {
		memset(lr, 0, (size_t)frames * 4);
		return;
	}
	if (b != blend_set) {	/* 0 % blend = 100 % separation */
		xmp_set_player(ctx, XMP_PLAYER_MIX, 100 - 2 * b);
		blend_set = b;
	}
	/* xmp_play_buffer would do this with a 1.7 KB frame info on core 1's
	 * 4 KB stack: here the frame info is static */
	while (frames > 0) {
		int n;
		if (have == 0) {
			if (xmp_play_frame(ctx) < 0) {
				memset(lr, 0, (size_t)frames * 4);
				cur_ended = 1;
				return;
			}
			xmp_get_frame_info(ctx, &fi);
			fbuf = (const int16_t *)fi.buffer;
			have = fi.buffer_size / 4;
			cur_pos = fi.pos;
			cur_row = fi.row;
			cur_rows = fi.num_rows;
			cur_voices = fi.virt_used;
			cur_ms = (uint32_t)fi.time;
			if (fi.loop_count > 0)
				cur_ended = 1;
			if (have <= 0) {
				have = 0;
				continue;
			}
		}
		n = frames < have ? frames : have;
		memcpy(lr, fbuf, (size_t)n * 4);
		lr += 2 * n;
		fbuf += 2 * n;
		have -= n;
		frames -= n;
	}
}

void xmplay_set_blend(int pc)
{
	blend = pc < 0 ? 0 : pc > 50 ? 50 : pc;
}

void xmplay_set_position(int seq_pos)
{
	if (!ctx)
		return;
	if (seq_pos < 0)
		seq_pos = 0;
	if (seq_pos >= seq_len)
		seq_pos = seq_len - 1;
	xmp_set_position(ctx, seq_pos);
	have = 0;
	cur_pos = seq_pos;
	cur_row = 0;
	cur_ended = 0;
}

void xmplay_info(xmplay_info_t *xi)
{
	memset(xi, 0, sizeof(*xi));
	if (!ctx)
		return;
	strcpy(xi->title, title);
	strcpy(xi->format, format);
	xi->seq_pos = cur_pos;
	xi->seq_len = seq_len;
	xi->row = cur_row;
	xi->rows = cur_rows;
	xi->channels = nchan;
	xi->voices = cur_voices;
	xi->played_ms = cur_ms;
	xi->length_ms = len_ms;
	xi->ended = cur_ended;
}
