/*
 * simimod - Bluetooth headphones (see bt.h)
 *
 * The A2DP source part follows the order of BTstack's example
 * a2dp_source_demo.c (BlueKitchen GmbH): SBC endpoint, SDP record,
 * codec configuration, stream start, sending when L2CAP can take a
 * packet.  The code is simimod's own.  Thanks also to yashturkar's
 * PicoPod, which showed A2DP working on the PicoCalc first.
 *
 * The radio is started as in FTP mode and in PicoC64 (cyw43_arch, polled):
 * BTstack runs in the main loop, from bt_service().
 *
 * Sound: core 1 hands each buffer to bt_tap() (after the volume), which
 * puts it in a ring.  A BTstack timer here (core 0, main loop)
 * takes it out, resamples it to the headphones' rate (linear), SBC
 * encodes it and sends it.  There is no clock of our own: the ring is
 * filled at exactly the playing rate by the audio DMA timer, so sending
 * what has arrived keeps time, and the ring's level is the buffer.
 *
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "hardware/sync.h"
#include "btstack.h"
#include "pico/btstack_run_loop_async_context.h"
#include "pico/btstack_hci_transport_cyw43.h"
#include "classic/btstack_sbc.h"
#include "classic/btstack_sbc_bluedroid.h"
#include "store.h"
#include "audio.h"
#include "bt.h"

#define KEYS_PATH "/SIMIMOD/BTKEYS.BIN"
#define KEYS_MAGIC 0x314b4253u	/* "SBK1" */

#define TICK_MS 4
#define CONNECT_MS 25000u
#define RING (1u << 13)		/* frames (stereo, 32 KB, taken when Bluetooth is first
				 * switched on): 256 ms at 32 kHz, 186 at 44.1, 170 at 48 */
static uint32_t ring_n = RING, ring_mask = RING - 1;	/* 16 KB if 32 will not fit */
#define PREBUF_MS 100		/* sound gathered before sending starts */
#define REBUF_MS 60		/* again after running out */
#define MAX_LAG_MS 150		/* more waiting than this: the oldest is dropped
				 * (the ring holds 170 ms at 48 kHz) */
#define STORE 1024		/* one media packet */

/* ---- state ---- */

static int stack_up;
static int held, held_streaming;	/* bt_hold: the ring given back for a module load */
static int ring_alloc(void);
static int hci_working;		/* BTstack's HCI is up (it stays up once it was) */
static volatile int state = BT_OFF;
static char msg[64] = "Off";
static btstack_packet_callback_registration_t hci_cb;
static btstack_timer_source_t tick;

static uint8_t sbc_caps[] = {
	(AVDTP_SBC_44100 << 4) | (AVDTP_SBC_48000 << 4) | AVDTP_SBC_STEREO | AVDTP_SBC_JOINT_STEREO,
	0xff,	/* any block length, subbands, allocation */
	2, 53	/* bitpool range */
};
static uint8_t sbc_conf[4];
static uint8_t sdp_buf[150];
static uint8_t seid;
static uint16_t cid;
static uint8_t peer[6];
static char peer_name[BT_NAME_LEN];
static uint32_t connect_t0, scan_t0, start_t0;
#define SCAN_MS 20000u	/* searching and reading names: give up after this */
static int auto_pending;
static uint8_t auto_addr[6];
static int keys_loaded;
static volatile int dropped, user_off;
/* connected, but no packet has gone for a while (seen after FTP mode):
 * disconnect and connect again by ourselves, as doing it by hand cured it */
static int redo;
static uint32_t prog_pk, prog_t, redo_t, redos;
#define STALL_MS 3000u

static btstack_sbc_encoder_bluedroid_t enc_state;
static const btstack_sbc_encoder_t *enc;
static uint32_t out_rate;
static int bitpool;

/* sending */
static uint8_t store[STORE];
static int st_frames, st_bytes, max_frames, ready, prebuf, streaming;
static uint32_t rtp_ts;
static int16_t pcm[256 * 2];
static uint32_t enc_us, enc_t0, load_pc;
static uint32_t gaps, skips, packets;
/* where the time goes, last second: the longest wait between two polls of
 * the radio, the longest a full packet waited to go, packets sent */
static uint32_t poll_last, poll_gap_cur, poll_gap_ms, wait_cur, wait_ms, ready_t, pk_last, pk_rate;

/* the ring: core 1 writes head, core 0 (here) writes tail; free running */
static uint32_t *ring;	/* RING frames, from the heap (XM/IT need the RAM when it is off) */
static volatile uint32_t r_head, r_tail;
static volatile uint32_t in_rate = 32000;
static volatile int tap_silent;	/* the last buffer from core 1 was all zeros (nothing playing) */

/* resampler */
static int16_t cur_l, cur_r, nxt_l, nxt_r;
static uint64_t frac;	/* 32.32: the position between cur and nxt */
static int primed;

/* found by a scan */
typedef struct {
	uint8_t addr[6];
	char name[BT_NAME_LEN];
	uint8_t psrm;
	uint16_t clk;
	int named;
} found_t;
static found_t found[BT_MAX_FOUND];
static int nfound, naming;

/* Searching has two parts that each keep the radio busy until their
 * event comes: the inquiry (GAP_EVENT_INQUIRY_COMPLETE) and one name
 * request at a time (HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE).  Nothing
 * new (a search, a connection) starts until both are over; a connection
 * asked for meanwhile waits in conn_wait.  Late answers from a search
 * that was stopped are matched by address and dropped. */
static int inq_busy, name_busy, stopping, conn_wait;
static uint8_t name_addr[6], conn_addr[6];
static uint32_t stop_t0;
static void do_connect(const uint8_t *a);
static void say(const char *s);

/* a disconnection we asked for is still going (a new connection waits) */
static int releasing;
static uint16_t old_cid;
static uint32_t release_t0;

static int radio_quiet(void) { return !inq_busy && !name_busy && !releasing; }

/* the search is over (or stopped) and the radio free: what next */
static void after_search(void)
{
	if (!radio_quiet())
		return;
	stopping = 0;
	if (conn_wait) {
		conn_wait = 0;
		if (state == BT_SCANNING || state == BT_IDLE) {
			state = BT_IDLE;
			do_connect(conn_addr);
		}
		return;
	}
	if (state == BT_SCANNING) {
		state = BT_IDLE;
		say(nfound ? "Pick one, Enter to connect" : "None found: is it in pairing mode?");
	}
}

/* stop searching: wait for both parts to answer (after_search) */
static void search_stop(void)
{
	if (!stopping)
		stop_t0 = to_ms_since_boot(get_absolute_time());
	stopping = 1;
	if (inq_busy)
		gap_inquiry_stop();
	if (name_busy)
		hci_send_cmd(&hci_remote_name_request_cancel, name_addr);
	after_search();
}

/* keys (the file): last used first */
typedef struct {
	uint8_t addr[6];
	uint8_t type, used;
	uint8_t key[16];
	char name[BT_NAME_LEN];
} bkey_t;
static bkey_t keys[BT_MAX_KEYS];
static volatile int keys_dirty;

/* the last events, with the time in seconds since start: L on the
 * Bluetooth page shows them (to find out what went wrong on a device) */
#define NLOG 12
static char logl[NLOG][40];
static int log_n;
static void blog(const char *fmt, ...)
{
	va_list ap;
	char *d = logl[log_n % NLOG];
	uint32_t ms = to_ms_since_boot(get_absolute_time());
	int k = snprintf(d, sizeof(logl[0]), "%lu.%lu ", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000 / 100));
	va_start(ap, fmt);
	vsnprintf(d + k, sizeof(logl[0]) - (size_t)k, fmt, ap);
	va_end(ap);
	log_n++;
}

int bt_log(int i, const char **line)	/* i = 0 newest; 0 when none */
{
	if (i >= NLOG || i >= log_n)
		return 0;
	*line = logl[(log_n - 1 - i) % NLOG];
	return 1;
}

static void say(const char *s)
{
	snprintf(msg, sizeof(msg), "%s", s);
	blog("%.32s", s);
}

void (*bt_progress)(int step, const char *what);
/* inside step 4, n 1..11: recorded (4 * 100 + n) but not drawn */
static void sub(int n)
{
	if (bt_progress)
		bt_progress(400 + n, NULL);
}

static void step(int n, const char *what)
{
	say(what);
	if (bt_progress)
		bt_progress(n, what);
}

/* everything runs in the main loop: nothing to lock against (core 1
 * only touches the ring) */
static void lock(void) {}
static void unlock(void) {}

/* ---- the ring (core 1 side) ---- */

static void __not_in_flash_func(bt_tap)(const int16_t *lr, int frames, uint32_t rate)
{
	uint32_t h = r_head, room = ring_n - 1 - (h - r_tail);
	if (!ring)
		return;
	int i;
	in_rate = rate;
	{
		int k, any = 0;
		for (k = 0; k < 2 * frames; ++k)
			any |= lr[k];
		tap_silent = !any;
	}
	if ((uint32_t)frames > room)
		frames = (int)room;	/* full: the newest is lost (sending stopped) */
	for (i = 0; i < frames; ++i)
		ring[(h + (uint32_t)i) & ring_mask] = (uint16_t)lr[2 * i] | ((uint32_t)(uint16_t)lr[2 * i + 1] << 16);
	__dmb();
	r_head = h + (uint32_t)frames;
}

static inline void ring_pop(int16_t *l, int16_t *r)
{
	uint32_t v = ring[r_tail & ring_mask];
	*l = (int16_t)(v & 0xffff);
	*r = (int16_t)(v >> 16);
	r_tail = r_tail + 1;
}

/* input frames needed for n output frames; step: input frames per
 * output frame, 32.32 */
static uint32_t need_in(uint64_t step, int n)
{
	return (uint32_t)((frac + step * (uint32_t)n) >> 32) + (primed ? 0 : 2);
}

/* n frames at out_rate into pcm[] (the ring has enough) */
static void resample(uint64_t step, int n)
{
	int i;
	if (!primed) {
		ring_pop(&cur_l, &cur_r);
		ring_pop(&nxt_l, &nxt_r);
		frac = 0;
		primed = 1;
	}
	for (i = 0; i < n; ++i) {
		int32_t f = (int32_t)((uint32_t)frac >> 17);	/* 15 bit */
		pcm[2 * i] = (int16_t)(cur_l + (((nxt_l - cur_l) * f) >> 15));
		pcm[2 * i + 1] = (int16_t)(cur_r + (((nxt_r - cur_r) * f) >> 15));
		frac += step;
		while (frac >= 0x100000000ull) {
			frac -= 0x100000000ull;
			cur_l = nxt_l;
			cur_r = nxt_r;
			ring_pop(&nxt_l, &nxt_r);
		}
	}
}

/* ---- sending (BTstack context) ---- */

static void stream_reset(void)
{
	st_frames = st_bytes = ready = 0;
	prebuf = 1;
	primed = 0;
	r_tail = r_head;
}

static void pump(void);

static void tick_fn(btstack_timer_source_t *ts)
{
	btstack_run_loop_set_timer(ts, TICK_MS);
	btstack_run_loop_add_timer(ts);
	pump();
}

/* encode what has arrived into the next packet; ask to send it once full */
static void pump(void)
{
	uint32_t lvl, rate = in_rate, now = time_us_32();
	uint64_t step;
	int n;
	if (now - enc_t0 >= 1000000) {
		load_pc = enc_us / 10000;
		poll_gap_ms = poll_gap_cur / 1000;
		poll_gap_cur = 0;
		wait_ms = wait_cur / 1000;
		wait_cur = 0;
		pk_rate = packets - pk_last;
		pk_last = packets;
		enc_us = 0;
		enc_t0 = now;
	}
	if (!streaming || ready || !enc || !ring)
		return;
	lvl = r_head - r_tail;
	if (prebuf) {
		if (lvl < rate * (prebuf == 1 ? PREBUF_MS : REBUF_MS) / 1000)
			return;
		if (prebuf == 1)
			blog("sending (in %lu, out %lu, mf %d)", (unsigned long)rate, (unsigned long)out_rate, max_frames);
		prebuf = 0;
	}
	if (lvl > rate * MAX_LAG_MS / 1000) {	/* fell behind: keep the newest */
		uint32_t keep = rate * PREBUF_MS / 1000;
		r_tail = r_head - keep;
		primed = 0;
		skips++;
		lvl = keep;
	}
	step = ((uint64_t)rate << 32) / out_rate;
	n = enc->num_audio_frames(&enc_state);
	while (!max_frames || st_frames < max_frames) {
		uint32_t t0;
		if (need_in(step, n) > lvl) {
			if (lvl < 4 && !st_frames) {	/* nothing came: core 1 held, or behind */
				if (!tap_silent)	/* running short of silence is not heard */
					gaps++;
				prebuf = 2;
			}
			break;
		}
		lvl -= need_in(step, n);
		t0 = time_us_32();
		resample(step, n);
		enc->encode_signed_16(&enc_state, pcm, &store[1 + st_bytes]);
		enc_us += time_us_32() - t0;
		st_bytes += enc->sbc_buffer_length(&enc_state);
		st_frames++;
		if (!max_frames) {	/* the frame size is known after the first one */
			int len = enc->sbc_buffer_length(&enc_state);
			int room = a2dp_max_media_payload_size(cid, seid);
			if (room > STORE)
				room = STORE;
			max_frames = len ? (room - 1) / len : 1;
			if (max_frames > 15)
				max_frames = 15;	/* 4 bits in the SBC header */
			if (max_frames < 1)
				max_frames = 1;
		}
	}
	if (max_frames && st_frames >= max_frames) {
		ready = 1;
		ready_t = time_us_32();
		a2dp_source_stream_endpoint_request_can_send_now(cid, seid);
	}
}

static void send_now(void)
{
	if (!ready || !st_frames)
		return;
	store[0] = (uint8_t)st_frames;
	if (a2dp_source_stream_send_media_payload_rtp(cid, seid, 0, rtp_ts, store, (uint16_t)(st_bytes + 1)) == ERROR_CODE_SUCCESS) {
		uint32_t w = time_us_32() - ready_t;
		if (w > wait_cur)
			wait_cur = w;
		rtp_ts += (uint32_t)st_frames * enc->num_audio_frames(&enc_state);
		packets++;
		if (packets == 1)
			blog("first packet sent (%d bytes)", st_bytes + 1);
		st_frames = st_bytes = ready = 0;
		pump();		/* the next one now, not at the next tick */
	} else {
		a2dp_source_stream_endpoint_request_can_send_now(cid, seid);
	}
}

/* ---- keys (BTstack calls these, in its context) ---- */

static int key_find(const uint8_t *a)
{
	int i;
	for (i = 0; i < BT_MAX_KEYS; ++i)
		if (keys[i].used && !memcmp(keys[i].addr, a, 6))
			return i;
	return -1;
}

/* move entry i to the front (last used first) */
static void key_front(int i)
{
	bkey_t k = keys[i];
	memmove(&keys[1], &keys[0], sizeof(bkey_t) * (size_t)i);
	keys[0] = k;
	keys_dirty = 1;
}

static void kdb_open(void) {}
static void kdb_set_local(bd_addr_t a) { (void)a; }
static void kdb_close(void) {}

static int kdb_get(bd_addr_t a, link_key_t key, link_key_type_t *type)
{
	int i = key_find(a);
	if (i < 0)
		return 0;
	memcpy(key, keys[i].key, 16);
	*type = (link_key_type_t)keys[i].type;
	return 1;
}

static void kdb_put(bd_addr_t a, link_key_t key, link_key_type_t type)
{
	int i = key_find(a);
	if (i < 0) {
		i = BT_MAX_KEYS - 1;	/* the oldest goes */
		memset(&keys[i], 0, sizeof(keys[i]));
		memcpy(keys[i].addr, a, 6);
		keys[i].used = 1;
	}
	memcpy(keys[i].key, key, 16);
	keys[i].type = (uint8_t)type;
	if (!memcmp(a, peer, 6) && peer_name[0])
		snprintf(keys[i].name, sizeof(keys[i].name), "%s", peer_name);
	key_front(i);
}

static void kdb_delete(bd_addr_t a)
{
	int i = key_find(a);
	if (i < 0)
		return;
	memmove(&keys[i], &keys[i + 1], sizeof(bkey_t) * (size_t)(BT_MAX_KEYS - 1 - i));
	memset(&keys[BT_MAX_KEYS - 1], 0, sizeof(bkey_t));
	keys_dirty = 1;
}

static int kdb_it_init(btstack_link_key_iterator_t *it) { it->context = (void *)0; return 1; }

static int kdb_it_next(btstack_link_key_iterator_t *it, bd_addr_t a, link_key_t key, link_key_type_t *type)
{
	uintptr_t i = (uintptr_t)it->context;
	while (i < BT_MAX_KEYS && !keys[i].used)
		i++;
	if (i >= BT_MAX_KEYS)
		return 0;
	memcpy(a, keys[i].addr, 6);
	memcpy(key, keys[i].key, 16);
	*type = (link_key_type_t)keys[i].type;
	it->context = (void *)(i + 1);
	return 1;
}

static void kdb_it_done(btstack_link_key_iterator_t *it) { (void)it; }

static const btstack_link_key_db_t keydb = {
	kdb_open, kdb_set_local, kdb_close, kdb_get, kdb_put, kdb_delete, kdb_it_init, kdb_it_next, kdb_it_done
};

static uint8_t kbuf[4 + sizeof(keys)];	/* not on core 0's small stack */

static void keys_load(void)
{
	uint8_t *b = kbuf;
	uint32_t n, magic;
	memset(keys, 0, sizeof(keys));
	keys_loaded = 1;
	if (store_read_into(KEYS_PATH, b, sizeof(kbuf), &n) != 0 || n != sizeof(kbuf))
		return;
	memcpy(&magic, b, 4);
	if (magic == KEYS_MAGIC)
		memcpy(keys, b + 4, sizeof(keys));
}

static void keys_save(void)
{
	uint8_t *b = kbuf;
	uint32_t magic = KEYS_MAGIC;
	lock();
	memcpy(b, &magic, 4);
	memcpy(b + 4, keys, sizeof(keys));
	keys_dirty = 0;
	unlock();
	store_write(KEYS_PATH, b, sizeof(kbuf));
}

/* ---- events ---- */

static void stream_off(void)
{
	if (streaming)
		blog("sound back to the speaker (%lu sent)", (unsigned long)packets);
	btstack_run_loop_remove_timer(&tick);
	streaming = 0;
	audio_set_tap(NULL);
	stream_reset();
}

static void to_idle(const char *why)
{
	stream_off();
	cid = 0;
	max_frames = 0;
	if (state == BT_OFF || state == BT_FAILED)
		return;		/* switched off meanwhile: stays off */
	state = BT_IDLE;
	say(why);
}

static void name_next(void)
{
	if (state == BT_SCANNING && !stopping)
		for (; naming < nfound; ++naming)
			if (!found[naming].named &&
			    gap_remote_name_request(found[naming].addr, found[naming].psrm, found[naming].clk | 0x8000) == 0) {
				name_busy = 1;
				memcpy(name_addr, found[naming].addr, 6);
				return;
			}
	after_search();
}

static void set_name(char *dst, const uint8_t *s, int len)
{
	int i;
	if (len >= BT_NAME_LEN)
		len = BT_NAME_LEN - 1;
	for (i = 0; i < len; ++i)
		dst[i] = (s[i] >= 32 && s[i] < 127) ? (char)s[i] : '?';
	dst[len] = 0;
}

static void set_peer(const uint8_t *a)
{
	int i;
	memcpy(peer, a, 6);
	peer_name[0] = 0;
	for (i = 0; i < nfound; ++i)
		if (!memcmp(found[i].addr, a, 6))
			snprintf(peer_name, sizeof(peer_name), "%s", found[i].name);
	if ((i = key_find(a)) >= 0 && !peer_name[0])
		snprintf(peer_name, sizeof(peer_name), "%s", keys[i].name);
	if (!peer_name[0])
		snprintf(peer_name, sizeof(peer_name), "%s", bd_addr_to_str(peer));
}

static void do_connect(const uint8_t *a)
{
	set_peer(a);
	enc = NULL;
	max_frames = 0;
	state = BT_CONNECTING;
	connect_t0 = to_ms_since_boot(get_absolute_time());
	say("Connecting...");
	if (a2dp_source_establish_stream(peer, &cid) != ERROR_CODE_SUCCESS) {
		cid = 0;
		to_idle("Could not start connecting");
	}
}

/* the chip is working (first time, or Bluetooth switched on again) */
static void now_ready(void)
{
	const uint8_t *to = auto_pending == 1 ? auto_addr : (auto_pending == 2 && keys[0].used) ? keys[0].addr : NULL;
	state = BT_IDLE;
	auto_pending = 0;
	gap_connectable_control(1);	/* the headphones may connect to us */
	say("On: S to search, Enter to connect");
	if (!to)
		return;
	if (radio_quiet()) {
		do_connect(to);
	} else {	/* the last disconnection first */
		memcpy(conn_addr, to, 6);
		conn_wait = 1;
		say("Waiting for the last disconnection...");
	}
}

static void hci_handler(uint8_t type, uint16_t ch, uint8_t *ev, uint16_t size)
{
	bd_addr_t a;
	(void)ch;
	if (type != HCI_EVENT_PACKET)
		return;
	switch (hci_event_packet_get_type(ev)) {
	case BTSTACK_EVENT_STATE:
		hci_working = btstack_event_state_get_state(ev) == HCI_STATE_WORKING;
		if (hci_working && state == BT_STARTING)
			now_ready();
		break;
	case HCI_EVENT_PIN_CODE_REQUEST:	/* old headphones: legacy pairing */
		hci_event_pin_code_request_get_bd_addr(ev, a);
		gap_pin_code_response(a, "0000");
		break;
	case GAP_EVENT_INQUIRY_RESULT: {
		uint32_t cod = gap_event_inquiry_result_get_class_of_device(ev);
		int i;
		if (state != BT_SCANNING || stopping)
			break;
		/* audio/video major class, or the rendering or audio service bits */
		if ((cod & 0x1f00) != 0x0400 && !(cod & 0x240000))
			break;
		gap_event_inquiry_result_get_bd_addr(ev, a);
		for (i = 0; i < nfound; ++i)
			if (!memcmp(found[i].addr, a, 6))
				break;
		if (i == nfound) {
			if (nfound == BT_MAX_FOUND)
				break;
			memset(&found[i], 0, sizeof(found[i]));
			memcpy(found[i].addr, a, 6);
			snprintf(found[i].name, sizeof(found[i].name), "%s", bd_addr_to_str(a));
			found[i].psrm = gap_event_inquiry_result_get_page_scan_repetition_mode(ev);
			found[i].clk = gap_event_inquiry_result_get_clock_offset(ev);
			nfound++;
		}
		if (gap_event_inquiry_result_get_name_available(ev) && gap_event_inquiry_result_get_name_len(ev)) {
			set_name(found[i].name, gap_event_inquiry_result_get_name(ev), gap_event_inquiry_result_get_name_len(ev));
			found[i].named = 1;
		}
		break;
	}
	case GAP_EVENT_INQUIRY_COMPLETE:
		if (!inq_busy)
			break;
		inq_busy = 0;
		if (state == BT_SCANNING && !stopping) {
			naming = 0;
			say("Reading names...");
			name_next();
		} else {
			after_search();
		}
		break;
	case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE:
		hci_event_remote_name_request_complete_get_bd_addr(ev, a);
		if (!name_busy || memcmp(a, name_addr, 6))
			break;		/* not ours, or from a search already over */
		name_busy = 0;
		if (state == BT_SCANNING && !stopping && naming < nfound && !memcmp(a, found[naming].addr, 6)) {
			if (hci_event_remote_name_request_complete_get_status(ev) == 0 && size > 9) {
				const char *nm = hci_event_remote_name_request_complete_get_remote_name(ev);
				set_name(found[naming].name, (const uint8_t *)nm, (int)strnlen(nm, (size_t)(size - 9)));
			}
			found[naming].named = 1;
			naming++;
		}
		name_next();
		break;
	}
}

static void a2dp_handler(uint8_t type, uint16_t ch, uint8_t *ev, uint16_t size)
{
	(void)ch;
	(void)size;
	if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(ev) != HCI_EVENT_A2DP_META)
		return;
	switch (hci_event_a2dp_meta_get_subevent_code(ev)) {
	case A2DP_SUBEVENT_SIGNALING_CONNECTION_ESTABLISHED: {
		uint8_t st = a2dp_subevent_signaling_connection_established_get_status(ev);
		uint16_t ecid = a2dp_subevent_signaling_connection_established_get_a2dp_cid(ev);
		blog("signal up cid %u st %02x (ours %u)", ecid, st, cid);
		if (ecid != cid) {
			/* The headphones connected to us by themselves (they do
			 * as soon as their last player shows up, at the same
			 * time as ours to them, which then fails with 0x0b):
			 * take theirs, as if it were ours. */
			if (st != ERROR_CODE_SUCCESS)
				break;
			if (state == BT_IDLE || state == BT_CONNECTING) {
				bd_addr_t a;
				a2dp_subevent_signaling_connection_established_get_bd_addr(ev, a);
				set_peer(a);
				cid = ecid;
				enc = NULL;
				max_frames = 0;
				state = BT_CONNECTING;
				connect_t0 = to_ms_since_boot(get_absolute_time());
				say("They connected to us: setting up the sound...");
			} else {
				a2dp_source_disconnect(ecid);	/* off, or busy with another */
			}
			break;
		}
		if (st == ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS) {
			/* they are connecting to us at the same time: wait for
			 * theirs (above); the 25 s connect timeout still holds */
			cid = 0;
			say("They are connecting to us...");
			break;
		}
		if (st != ERROR_CODE_SUCCESS) {
			char s[48];
			snprintf(s, sizeof(s), "Could not connect (0x%02x)", st);
			to_idle(s);
		} else {
			say("Connected, setting up the sound...");
		}
		break;
	}
	case A2DP_SUBEVENT_SIGNALING_MEDIA_CODEC_SBC_CONFIGURATION: {
		uint8_t cm, am;
		btstack_sbc_channel_mode_t mode;
		if (a2dp_subevent_signaling_media_codec_sbc_configuration_get_a2dp_cid(ev) != cid &&
		    (cid || (state != BT_IDLE && state != BT_CONNECTING)))
			break;	/* (with cid 0, theirs may come before we know it) */
		cm = a2dp_subevent_signaling_media_codec_sbc_configuration_get_channel_mode(ev);
		am = a2dp_subevent_signaling_media_codec_sbc_configuration_get_allocation_method(ev);
		mode = cm == AVDTP_CHANNEL_MODE_JOINT_STEREO ? SBC_CHANNEL_MODE_JOINT_STEREO :
		       cm == AVDTP_CHANNEL_MODE_STEREO ? SBC_CHANNEL_MODE_STEREO :
		       cm == AVDTP_CHANNEL_MODE_DUAL_CHANNEL ? SBC_CHANNEL_MODE_DUAL_CHANNEL : SBC_CHANNEL_MODE_MONO;
		out_rate = a2dp_subevent_signaling_media_codec_sbc_configuration_get_sampling_frequency(ev);
		bitpool = a2dp_subevent_signaling_media_codec_sbc_configuration_get_max_bitpool_value(ev);
		blog("SBC %lu Hz bp %d cm %u", (unsigned long)out_rate, bitpool, cm);
		enc = btstack_sbc_encoder_bluedroid_init_instance(&enc_state);
		enc->configure(&enc_state, SBC_MODE_STANDARD,
			       a2dp_subevent_signaling_media_codec_sbc_configuration_get_block_length(ev),
			       a2dp_subevent_signaling_media_codec_sbc_configuration_get_subbands(ev),
			       (btstack_sbc_allocation_method_t)(am - 1), (uint16_t)out_rate, (uint8_t)bitpool, mode);
		max_frames = 0;
		break;
	}
	case A2DP_SUBEVENT_STREAM_ESTABLISHED:
		blog("stream est cid %u st %02x enc %d", a2dp_subevent_stream_established_get_a2dp_cid(ev),
		     a2dp_subevent_stream_established_get_status(ev), enc != NULL);
		if (!cid && (state == BT_IDLE || state == BT_CONNECTING) &&
		    a2dp_subevent_stream_established_get_status(ev) == ERROR_CODE_SUCCESS) {
			bd_addr_t a;	/* theirs, not seen before: take it */
			a2dp_subevent_stream_established_get_bd_addr(ev, a);
			set_peer(a);
			cid = a2dp_subevent_stream_established_get_a2dp_cid(ev);
			state = BT_CONNECTING;
		}
		if (a2dp_subevent_stream_established_get_a2dp_cid(ev) != cid)
			break;
		if (a2dp_subevent_stream_established_get_status(ev) != ERROR_CODE_SUCCESS || !enc)
			to_idle("The headphones refused the sound");
		else
			a2dp_source_start_stream(cid, seid);
		break;
	case A2DP_SUBEVENT_STREAM_STARTED: {
		int i;
		prog_t = to_ms_since_boot(get_absolute_time());
		prog_pk = packets;
		blog("stream started cid %u (ours %u) rate %lu", a2dp_subevent_stream_started_get_a2dp_cid(ev), cid,
		     (unsigned long)in_rate);
		if (a2dp_subevent_stream_started_get_a2dp_cid(ev) != cid)
			break;
		if (!held && !ring_alloc()) {	/* a big module took the RAM */
			blog("no RAM for the sound buffer");
			say("Not enough RAM for Bluetooth with this module: the speaker");
			user_off = 1;
			a2dp_source_disconnect(cid);
			break;
		}
		stream_reset();
		rtp_ts = 0;
		gaps = skips = packets = 0;
		state = BT_STREAMING;
		if (held)	/* a module is loading: the sound goes on after (bt_hold) */
			held_streaming = 1;
		else
			streaming = 1;
		btstack_run_loop_remove_timer(&tick);
		btstack_run_loop_set_timer(&tick, TICK_MS);
		btstack_run_loop_add_timer(&tick);
		user_off = 0;
		if (!held)
			audio_set_tap(bt_tap);
		say("Playing through Bluetooth");
		if ((i = key_find(peer)) >= 0) {
			if (!keys[i].name[0] && peer_name[0])
				snprintf(keys[i].name, sizeof(keys[i].name), "%s", peer_name);
			if (i)
				key_front(i);
		}
		break;
	}
	case A2DP_SUBEVENT_STREAMING_CAN_SEND_MEDIA_PACKET_NOW:
		if (a2dp_subevent_streaming_can_send_media_packet_now_get_a2dp_cid(ev) == cid)
			send_now();
		break;
	case A2DP_SUBEVENT_STREAM_SUSPENDED:
		blog("suspended by them");
		/* the headphones paused the stream (a call, a button): ask again */
		if (a2dp_subevent_stream_suspended_get_a2dp_cid(ev) == cid && state == BT_STREAMING) {
			streaming = 0;
			stream_reset();
			a2dp_source_start_stream(cid, seid);
		}
		break;
	case A2DP_SUBEVENT_STREAM_RELEASED:
		blog("stream released");
		if (a2dp_subevent_stream_released_get_a2dp_cid(ev) == cid && state == BT_STREAMING)
			stream_off();
		break;
	case A2DP_SUBEVENT_SIGNALING_CONNECTION_RELEASED:
		blog("released cid %u (ours %u, old %u)", a2dp_subevent_signaling_connection_released_get_a2dp_cid(ev), cid, old_cid);
		if (releasing && a2dp_subevent_signaling_connection_released_get_a2dp_cid(ev) == old_cid) {
			releasing = 0;
			after_search();	/* a connection waiting for this goes now */
			break;
		}
		if (a2dp_subevent_signaling_connection_released_get_a2dp_cid(ev) == cid) {
			if (redo) {	/* our own restart of a silent stream */
				redo = 0;
				to_idle("Sound stopped going out: connecting again");
				if (state == BT_IDLE)
					do_connect(peer);
				break;
			}
			if (state == BT_STREAMING && !user_off)
				dropped = 1;
			to_idle(user_off ? "Disconnected: the speaker again" : "Connection lost: the speaker again");
		}
		break;
	}
}

/* ---- the API (main loop) ---- */

/* the ring: 32 KB, or 16 KB when that will not fit.  Only with RAM to
 * spare after it: code here and in the radio driver does not all cope
 * with a malloc that fails (a hang), so the last KBs are never taken. */
#define RAM_SPARE (24 * 1024)
void heap_free(uint32_t *total, uint32_t *largest);	/* main.c */

static int ring_alloc(void)
{
	uint32_t tot, big;
	if (ring)
		return 1;
	heap_free(&tot, &big);
	for (ring_n = RING; ring_n >= RING / 2; ring_n /= 2)
		if (big >= ring_n * sizeof(uint32_t) + RAM_SPARE &&
		    (ring = malloc(ring_n * sizeof(uint32_t))) != NULL) {
			ring_mask = ring_n - 1;
			return 1;
		}
	ring_n = RING;
	return 0;
}

/* Loading an XM or IT module needs every KB at its peak: the ring is
 * given back meanwhile (the headphones hear nothing, as they would
 * anyway between tunes) and taken again after (held: above). */

void bt_hold(int on)
{
	if (on && !held) {
		held = 1;
		held_streaming = streaming;
		if (streaming) {
			audio_set_tap(NULL);
			streaming = 0;
			sleep_ms(2);	/* core 1 out of bt_tap (one buffer is 23 ms or more) */
		}
		r_tail = r_head;
		/* core 1 has let go (audio_set_source waits for it before a load) */
		free(ring);
		ring = NULL;
	} else if (!on && held) {
		held = 0;
		if (!ring_alloc()) {
			if (held_streaming) {
				blog("no RAM left for the sound buffer");
				say("Not enough RAM for Bluetooth with this module: the speaker");
				stream_off();
			}
			return;
		}
		if (held_streaming && state == BT_STREAMING) {
			stream_reset();
			streaming = 1;
			audio_set_tap(bt_tap);
		}
	}
}

/* BTstack and the radio, set up once: after that, Bluetooth on and off
 * is only BTstack's power (as PicoC64 does; taking the radio down again
 * after Bluetooth has run crashed) */
static int setup(void)
{
	avdtp_stream_endpoint_t *ep;
	if (!ring_alloc())
		return -2;
	step(2, "radio chip driver");
	/* as 0.13.3, which worked: worldwide here; FTP mode gives Wi-Fi its
	 * own country= when it shares the radio (ftp_net.c) */
	if (cyw43_arch_init_with_country(CYW43_COUNTRY_WORLDWIDE))
		return -1;
	state = BT_STARTING;
	start_t0 = to_ms_since_boot(get_absolute_time());
	step(4, "BTstack set-up");
	sub(1);
	btstack_memory_init();
	sub(2);
	btstack_run_loop_init(btstack_run_loop_async_context_get_instance(cyw43_arch_async_context()));
	sub(3);
	hci_init(hci_transport_cyw43_instance(), NULL);
	sub(4);
	hci_set_link_key_db(&keydb);
	hci_set_inquiry_mode(INQUIRY_MODE_RSSI_AND_EIR);
	hci_set_master_slave_policy(0);
	sub(5);
	gap_set_local_name("simimod");
	gap_set_class_of_device(0x200408);	/* audio service, audio/video: a player */
	sub(6);
	l2cap_init();
	sub(7);
	a2dp_source_init();
	a2dp_source_register_packet_handler(a2dp_handler);
	sub(8);
	ep = a2dp_source_create_stream_endpoint(AVDTP_AUDIO, AVDTP_CODEC_SBC, sbc_caps, sizeof(sbc_caps), sbc_conf,
						sizeof(sbc_conf));
	if (ep) {
		avdtp_set_preferred_sampling_frequency(ep, 44100);
		seid = avdtp_local_seid(ep);
	}
	sub(9);
	sdp_init();
	memset(sdp_buf, 0, sizeof(sdp_buf));
	a2dp_source_create_sdp_record(sdp_buf, sdp_create_service_record_handle(), AVDTP_SOURCE_FEATURE_MASK_PLAYER, NULL, NULL);
	sdp_register_service(sdp_buf);
	sub(10);
	hci_cb.callback = hci_handler;
	hci_add_event_handler(&hci_cb);
	btstack_run_loop_set_timer_handler(&tick, tick_fn);	/* added when sound starts */
	sub(11);
	enc_t0 = time_us_32();
	stack_up = 1;
	return ep ? 0 : -1;
}

int bt_start(const uint8_t *to, int to_last)
{
	int r;
	if (state != BT_OFF && state != BT_FAILED)
		return 0;
	step(1, "reading the keys");
	keys_load();
	if (!stack_up && (r = setup()) != 0) {
		say(r == -2 ? "Not enough RAM free for Bluetooth (stop the tune first)" : "The radio chip did not start");
		state = BT_FAILED;
		return -1;
	}
	auto_pending = to ? 1 : to_last ? 2 : 0;
	if (to)
		memcpy(auto_addr, to, 6);
	nfound = 0;
	user_off = 0;
	state = BT_STARTING;
	start_t0 = to_ms_since_boot(get_absolute_time());
	if (hci_working) {	/* switched on again: the chip never went off */
		if (bt_progress)
			bt_progress(0, NULL);
		now_ready();
		return 0;
	}
	if (hci_get_state() != HCI_STATE_OFF) {	/* still starting from before */
		step(6, "waiting for the chip");
		return 0;
	}
	/* loads the Bluetooth firmware into the chip (the first time) */
	step(5, "Bluetooth firmware");
	if (hci_power_control(HCI_POWER_ON) != 0) {
		state = BT_FAILED;
		say("Bluetooth firmware did not load (o: try again)");
		return -1;
	}
	step(6, "waiting for the chip");
	return 0;
}

void bt_stop(void)
{
	if (bt_progress)
		bt_progress(0, NULL);	/* the start is over, whatever happened */
	if (keys_dirty)
		keys_save();
	if (state == BT_OFF)
		return;
	user_off = 1;
	redo = 0;
	stream_off();
	conn_wait = 0;
	auto_pending = 0;
	/* "Off" leaves BTstack and the chip running, idle: no connection, no
	 * search.  Powering BTstack down and up again (0.13.6) left the chip
	 * not answering; idle it costs little. */
	if (stack_up) {
		if (inq_busy || name_busy)
			search_stop();
		gap_connectable_control(0);	/* off: they cannot connect to us */
		if (cid && a2dp_source_disconnect(cid) == ERROR_CODE_SUCCESS) {
			old_cid = cid;
			releasing = 1;
			release_t0 = to_ms_since_boot(get_absolute_time());
		}
		bt_poll();
	}
	state = BT_OFF;
	cid = 0;
	enc = NULL;
	say("Off");
}

int bt_radio_up(void) { return stack_up; }

/* never inside itself (a screen update reached from a Bluetooth event
 * would otherwise poll again in the middle of that event) */
static int in_poll;

void bt_poll(void)
{
	if (stack_up && !in_poll) {
		uint32_t now = time_us_32();
		if (streaming && now - poll_last > poll_gap_cur)
			poll_gap_cur = now - poll_last;
		poll_last = now;
		in_poll = 1;
		cyw43_arch_poll();
		in_poll = 0;
	}
}

void bt_poll_streaming(void)
{
	if (state == BT_STREAMING)
		bt_poll();
}

int bt_state(void) { return state; }
const char *bt_msg(void) { return msg; }
const char *bt_peer(void) { return peer_name; }

void bt_scan(void)
{
	if (state != BT_IDLE)
		return;
	if (!radio_quiet() || conn_wait) {
		say("Still busy from the last search: try again");
		return;
	}
	lock();
	nfound = 0;
	naming = 0;
	stopping = 0;
	if (gap_inquiry_start(5) == 0) {	/* 5 x 1.28 s */
		inq_busy = 1;
		state = BT_SCANNING;
		scan_t0 = to_ms_since_boot(get_absolute_time());
		say("Searching (put the headphones in pairing mode)...");
	} else {
		say("Could not search");
	}
	unlock();
}

int bt_list(bt_dev_t *out, int max)
{
	int i, j, n = 0;
	if (state == BT_OFF && !keys_loaded)
		keys_load();
	lock();
	for (i = 0; i < BT_MAX_KEYS && n < max; ++i)
		if (keys[i].used) {
			memcpy(out[n].addr, keys[i].addr, 6);
			snprintf(out[n].name, sizeof(out[n].name), "%s", keys[i].name[0] ? keys[i].name : bd_addr_to_str(keys[i].addr));
			out[n].paired = 1;
			n++;
		}
	for (i = 0; i < nfound && n < max; ++i) {
		for (j = 0; j < n; ++j)
			if (!memcmp(out[j].addr, found[i].addr, 6))
				break;
		if (j < n)
			continue;
		memcpy(out[n].addr, found[i].addr, 6);
		snprintf(out[n].name, sizeof(out[n].name), "%s", found[i].name);
		out[n].paired = 0;
		n++;
	}
	unlock();
	return n;
}

int bt_connect(const uint8_t addr[6])
{
	if (state != BT_IDLE && state != BT_SCANNING)
		return -1;
	lock();
	if (state == BT_SCANNING || !radio_quiet()) {
		/* the search must finish first: connect when it has */
		memcpy(conn_addr, addr, 6);
		conn_wait = 1;
		say("Stopping the search, then connecting...");
		search_stop();
	} else {
		do_connect(addr);
	}
	unlock();
	return 0;
}

void bt_disconnect(void)
{
	if (state != BT_CONNECTING && state != BT_STREAMING)
		return;
	lock();
	user_off = 1;
	stream_off();
	if (cid && a2dp_source_disconnect(cid) == ERROR_CODE_SUCCESS) {
		say("Disconnecting...");
	} else {
		to_idle("Disconnected: the speaker again");
	}
	unlock();
}

void bt_forget(const uint8_t addr[6])
{
	if (state == BT_OFF) {
		keys_load();
		{
			int i = key_find(addr);
			if (i >= 0) {
				memmove(&keys[i], &keys[i + 1], sizeof(bkey_t) * (size_t)(BT_MAX_KEYS - 1 - i));
				memset(&keys[BT_MAX_KEYS - 1], 0, sizeof(bkey_t));
				keys_save();
			}
		}
		return;
	}
	lock();
	gap_drop_link_key_for_bd_addr((uint8_t *)addr);
	kdb_delete((uint8_t *)addr);
	unlock();
}

void bt_stats(bt_stats_t *s)
{
	uint32_t r = in_rate;
	s->rate = out_rate;
	s->bitpool = bitpool;
	s->frames = max_frames;
	s->load_pc = (int)load_pc;
	s->buffered_ms = r ? (r_head - r_tail) * 1000u / r : 0;
	s->gaps = gaps;
	s->skips = skips;
	s->packets = packets;
	s->redos = redos;
	s->poll_gap_ms = poll_gap_ms;
	s->wait_ms = wait_ms;
	s->pk_rate = pk_rate;
	s->pk_need = (enc && max_frames) ? out_rate / ((uint32_t)max_frames * (uint32_t)enc->num_audio_frames(&enc_state)) : 0;
}

int bt_dropped(void)
{
	int d = dropped;
	dropped = 0;
	return d;
}

void bt_service(void)
{
	bt_poll();	/* runs BTstack: events, timers, sending */
	if (releasing && to_ms_since_boot(get_absolute_time()) - release_t0 >= 6000u) {
		blog("release timed out");
		releasing = 0;
		after_search();
	}
	if (state == BT_OFF || state == BT_FAILED)
		return;
	if (keys_dirty)
		keys_save();
	if (state == BT_STREAMING && !redo) {
		uint32_t now = to_ms_since_boot(get_absolute_time());
		/* no sound to send (core 1 held for a flash write) is not a stall */
		if (packets != prog_pk || prebuf || r_head - r_tail < in_rate / 10) {
			prog_pk = packets;
			prog_t = now;
		} else if (now - prog_t >= STALL_MS && now - redo_t >= 20000u) {
			blog("stall: ring %lu, restarting", (unsigned long)(r_head - r_tail));
			redo = 1;	/* at most once in 20 s */
			redo_t = now;
			redos++;
			stream_off();
			if (cid)
				a2dp_source_disconnect(cid);
		}
	}
	if (state == BT_STARTING && to_ms_since_boot(get_absolute_time()) - start_t0 >= 20000u) {
		char s[64];
		int hs = (int)hci_get_state();
		bt_stop();
		state = BT_FAILED;
		snprintf(s, sizeof(s), "The Bluetooth chip did not answer (HCI %d; o: again)", hs);
		say(s);
		return;
	}
	if (state == BT_SCANNING && !stopping && to_ms_since_boot(get_absolute_time()) - scan_t0 >= SCAN_MS)
		search_stop();
	/* an answer that never comes (radio reset): free it after 10 s */
	if (stopping && to_ms_since_boot(get_absolute_time()) - stop_t0 >= 10000u) {
		inq_busy = name_busy = 0;
		after_search();
	}
	if (state == BT_CONNECTING &&
	    to_ms_since_boot(get_absolute_time()) - connect_t0 >= CONNECT_MS) {
		lock();
		if (cid)
			a2dp_source_disconnect(cid);
		to_idle("No answer: is it switched on, in range?");
		unlock();
	}
}

/* cyw43_arch_init() (FTP mode) calls these when the chip's Bluetooth is
 * built in.  The SDK's versions set up BTstack with pairing keys in
 * flash; simimod keeps Bluetooth to itself (above) and the keys on the
 * card, so in FTP mode Bluetooth stays down. */
bool btstack_cyw43_init(async_context_t *context)
{
	(void)context;
	return true;
}

void btstack_cyw43_deinit(async_context_t *context)
{
	(void)context;
}
