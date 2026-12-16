/*
 * simimod - PicoCalc PWM + DMA audio (see audio.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/flash.h"
#include "hardware/pwm.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/clocks.h"
#include "audio.h"

#define PIN_L 26
#define PIN_R 27
#define PWM_WRAP 1023		/* 10 bit: carrier = clk_sys / 1024 (146 kHz at 150 MHz) */
#define PWM_MID  512

static uint32_t buf[2][AUDIO_FRAMES];	/* CC words: B (right) << 16 | A (left) */
static int16_t mix[AUDIO_FRAMES * 2];
static int dch[2], dtimer, slice;
static uint32_t rate_set;
static uint16_t tim_x, tim_y;	/* the DMA timer's fraction, while running */
static int held;

/* the source: core 0 writes a slot and points cur at it; core 1 says
 * which change it has taken (gen_seen) once a fill with it is done, so
 * after audio_set_source returns the old source is not in use */
typedef struct { audio_source_t fn; void *ctx; } src_t;
static src_t slot[2];
static src_t *volatile cur;
static volatile uint32_t gen_req, gen_seen;
static volatile int volume = AUDIO_VOL_UNITY / 2;	/* start quiet: small speakers */
static volatile uint8_t need[2];	/* buffer finished, wants refilling */
static volatile uint32_t underruns;
static volatile int peak_l, peak_r, load_pc;
static volatile audio_tap_t tap;

/* ------------------------------------------------------------------ */

static inline int soft_clip(int x)
{
	/* linear to +-24576, then a quarter slope, then hard limit */
	if (x > 24576) {
		x = 24576 + ((x - 24576) >> 2);
		if (x > 32767)
			x = 32767;
	} else if (x < -24576) {
		x = -24576 + ((x + 24576) >> 2);
		if (x < -32768)
			x = -32768;
	}
	return x;
}

static void __not_in_flash_func(fill)(int b)
{
	uint32_t gen = gen_req;
	src_t *sp = cur;
	audio_source_t fn = sp ? sp->fn : NULL;
	void *ctx = sp ? sp->ctx : NULL;
	int i, v = volume, pl = 0, pr = 0;
	audio_tap_t tp = tap;
	uint32_t t0 = time_us_32(), t;

	if (fn)
		fn(ctx, mix, AUDIO_FRAMES);
	else
		memset(mix, 0, sizeof(mix));
	t = time_us_32() - t0;
	load_pc = (int)((uint64_t)t * rate_set / (AUDIO_FRAMES * 10000ull));

	for (i = 0; i < AUDIO_FRAMES; ++i) {
		int l = soft_clip((mix[2 * i] * v) >> 4);
		int r = soft_clip((mix[2 * i + 1] * v) >> 4);
		int al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
		if (al > pl)
			pl = al;
		if (ar > pr)
			pr = ar;
		/* -32768..32767 -> 0..1023 */
		buf[b][i] = ((uint32_t)((r + 32768) >> 6) << 16) | (uint32_t)((l + 32768) >> 6);
		mix[2 * i] = (int16_t)l;
		mix[2 * i + 1] = (int16_t)r;
	}
	if (tp) {
		tp(mix, AUDIO_FRAMES, rate_set);
		for (i = 0; i < AUDIO_FRAMES; ++i)
			buf[b][i] = (PWM_MID << 16) | PWM_MID;
	}
	peak_l = pl;
	peak_r = pr;
	gen_seen = gen;
}

/* DMA IRQ 1, handled on core 1: buffer i has been sent, the other one
 * is playing now */
static void __not_in_flash_func(dma_irq)(void)
{
	int i;
	for (i = 0; i < 2; ++i) {
		if (dma_channel_get_irq1_status(dch[i])) {
			dma_channel_acknowledge_irq1(dch[i]);
			dma_channel_set_read_addr(dch[i], buf[i], false);
			if (need[1 - i])
				underruns++;	/* the next buffer was never refilled */
			need[i] = 1;
		}
	}
}

static void core1_main(void)
{
	flash_safe_execute_core_init();	/* core 0 may write flash (the SoundFont): it can stop us */
	irq_set_exclusive_handler(DMA_IRQ_1, dma_irq);
	dma_channel_set_irq1_enabled(dch[0], true);
	dma_channel_set_irq1_enabled(dch[1], true);
	irq_set_enabled(DMA_IRQ_1, true);
	dma_channel_start(dch[0]);
	for (;;) {
		int i;
		while (!need[0] && !need[1])
			__wfe();
		for (i = 0; i < 2; ++i) {
			if (need[i]) {
				fill(i);
				need[i] = 0;
			}
		}
	}
}

/* best X / Y with clk * X / Y close to rate (both 16 bit) */
static void timer_fraction(uint32_t clk, uint32_t rate, uint16_t *px, uint16_t *py)
{
	uint32_t y, bx = 1, by = clk / rate;
	uint64_t best = ~0ull;
	for (y = 1; y <= 65535; ++y) {
		uint64_t x = ((uint64_t)rate * y + clk / 2) / clk;
		uint64_t got, err;
		if (x == 0 || x > 65535)
			continue;
		got = (uint64_t)clk * x / y;
		err = got > rate ? got - rate : rate - got;
		if (err < best) {
			best = err;
			bx = (uint32_t)x;
			by = y;
			if (!err)
				break;
		}
	}
	*px = (uint16_t)bx;
	*py = (uint16_t)by;
}

uint32_t audio_init(uint32_t rate)
{
	pwm_config pc;
	uint16_t x, y;
	uint32_t clk = clock_get_hz(clk_sys);
	int i, lvl;

	/* PWM: both pins on one slice, idle at mid level */
	gpio_set_function(PIN_L, GPIO_FUNC_PWM);
	gpio_set_function(PIN_R, GPIO_FUNC_PWM);
	slice = pwm_gpio_to_slice_num(PIN_L);
	pc = pwm_get_default_config();
	pwm_config_set_wrap(&pc, PWM_WRAP);
	pwm_config_set_clkdiv_int(&pc, 1);
	pwm_init(slice, &pc, false);
	pwm_set_both_levels(slice, 0, 0);
	pwm_set_enabled(slice, true);
	/* ramp up to the mid level slowly: no thump at switch-on */
	for (lvl = 0; lvl <= PWM_MID; lvl += 4) {
		pwm_set_both_levels(slice, lvl, lvl);
		sleep_us(200);
	}
	for (i = 0; i < AUDIO_FRAMES; ++i)
		buf[0][i] = buf[1][i] = (PWM_MID << 16) | PWM_MID;

	/* pacing */
	dtimer = dma_claim_unused_timer(true);
	timer_fraction(clk, rate, &x, &y);
	dma_timer_set_fraction(dtimer, x, y);
	tim_x = x;
	tim_y = y;
	rate_set = (uint32_t)((uint64_t)clk * x / y);

	/* two channels, each chained to the other */
	dch[0] = dma_claim_unused_channel(true);
	dch[1] = dma_claim_unused_channel(true);
	for (i = 0; i < 2; ++i) {
		dma_channel_config c = dma_channel_get_default_config(dch[i]);
		channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
		channel_config_set_read_increment(&c, true);
		channel_config_set_write_increment(&c, false);
		channel_config_set_dreq(&c, dma_get_timer_dreq(dtimer));
		channel_config_set_chain_to(&c, dch[1 - i]);
		dma_channel_configure(dch[i], &c, &pwm_hw->slice[slice].cc, buf[i], AUDIO_FRAMES, false);
	}
	multicore_launch_core1(core1_main);
	return rate_set;
}

uint32_t audio_rate(void) { return rate_set; }

/* a new sample rate, with nothing playing; the last few are remembered
 * (finding the fraction takes a moment) */
uint32_t audio_set_rate(uint32_t rate)
{
	static struct { uint32_t want, clk; uint16_t x, y; } memo[4];
	static int next;
	uint32_t clk = clock_get_hz(clk_sys);
	uint16_t x = 0, y = 0;
	int i;
	if (!rate_set || !rate)
		return rate_set;
	for (i = 0; i < 4; ++i)
		if (memo[i].want == rate && memo[i].clk == clk) {
			x = memo[i].x;
			y = memo[i].y;
		}
	if (!x) {
		timer_fraction(clk, rate, &x, &y);
		memo[next].want = rate;
		memo[next].clk = clk;
		memo[next].x = x;
		memo[next].y = y;
		next = (next + 1) & 3;
	}
	tim_x = x;
	tim_y = y;
	if (!held)
		dma_timer_set_fraction(dtimer, x, y);
	rate_set = (uint32_t)((uint64_t)clk * x / y);
	return rate_set;
}

void audio_set_source(audio_source_t fn, void *ctx)
{
	src_t *s = cur == &slot[0] ? &slot[1] : &slot[0];
	uint32_t t0, g;
	s->fn = fn;
	s->ctx = ctx;
	__dmb();
	cur = s;
	g = ++gen_req;
	if (!rate_set)
		return;		/* not started yet */
	/* wait (at most 100 ms) until core 1 has done a fill with it */
	t0 = time_us_32();
	while ((int32_t)(gen_seen - g) < 0 && time_us_32() - t0 < 100000)
		tight_loop_contents();
}

void audio_set_volume(int v)
{
	volume = v < 0 ? 0 : v > AUDIO_VOL_MAX ? AUDIO_VOL_MAX : v;
}

int audio_volume(void) { return volume; }

void audio_levels(int *l, int *r)
{
	*l = peak_l;
	*r = peak_r;
}

uint32_t audio_underruns(void) { return underruns; }
void audio_clear_underruns(void) { underruns = 0; }


/* stop the sound cleanly while the flash is written: the buffers go to
 * the mid level, and once the DMA is playing them its timer is stopped,
 * so the PWM holds the mid level.  (With core 1 held by a flash write,
 * nothing resets the DMA's read address, and it would run on past the
 * buffers into whatever memory follows: the crackles.) */
void audio_hold(void)
{
	int i;
	audio_set_source(NULL, NULL);
	if (held || !rate_set)
		return;
	for (i = 0; i < AUDIO_FRAMES; ++i)
		buf[0][i] = buf[1][i] = (PWM_MID << 16) | PWM_MID;
	peak_l = peak_r = 0;
	sleep_ms(2 * AUDIO_FRAMES * 1000 / rate_set + 5);	/* both buffers played once */
	dma_timer_set_fraction(dtimer, 0, 1);	/* no more requests: the DMA waits */
	held = 1;
}

void audio_release(void)
{
	if (!held)
		return;
	held = 0;
	underruns = 0;
	dma_timer_set_fraction(dtimer, tim_x, tim_y);
}

int audio_load(void) { return load_pc; }

void audio_set_tap(audio_tap_t fn) { tap = fn; }
