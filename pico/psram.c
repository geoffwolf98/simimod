/*
 * simimod - the PicoCalc's 8 MB PSRAM (see psram.h)
 * Licence: 0BSD (see COPYING).
 */
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/dma.h"
#include "hardware/sync.h"
#include "psram.h"
#include "psram.pio.h"

#define PIN_MOSI 2
#define PIN_MISO 3
#define PIN_CS   20	/* and SCK on 21: side-set needs them next to each other */

#define RD_MAX 31	/* data bytes in one fast read: 255 bits less 40 */
static uint32_t rd_max = RD_MAX;	/* less when slower: CS low for under 8 us */
#define WR_MAX 27	/* in one write: 255 bits less 32 */
#define PAGE   1024	/* the chip wraps a burst at this */

static PIO pio = pio0;
static int sm = -1;
static uint off_safe;
static int tuned_loaded;
static uint off_tuned;
static uint16_t tuned_ins[10];
static struct pio_program tuned_prog = { tuned_ins, 10, -1 };
static int cur_period;		/* clocks per bit read; 0: the safe program */
static uint32_t cur_sck;
static int dma_tx = -1, dma_rx = -1;
#define CMD_MAX 1024		/* command bytes per DMA run: 146 reads, 4 KB */
static uint8_t cmdbuf[CMD_MAX + 8];

static inline void put8(uint8_t b)
{
	while (pio_sm_is_tx_fifo_full(pio, sm))
		;
	*(volatile uint8_t *)&pio->txf[sm] = b;	/* 8-bit write: lands in bits 31..24 too */
}

static inline uint8_t get8(void)
{
	while (pio_sm_is_rx_fifo_empty(pio, sm))
		;
	return (uint8_t)pio->rxf[sm];
}

static void cmd_only(uint8_t c)
{
	put8(8);
	put8(0);
	put8(c);
	while (!pio_sm_is_tx_fifo_empty(pio, sm))
		;
	sleep_us(2);	/* the last bits go out */
}

static void start(uint off, uint wrap_top, int div, int bypass)
{
	pio_sm_config c = pio_get_default_sm_config();
	sm_config_set_wrap(&c, off, off + wrap_top);
	sm_config_set_sideset(&c, 2, false, false);
	sm_config_set_out_pins(&c, PIN_MOSI, 1);
	sm_config_set_in_pins(&c, PIN_MISO);
	sm_config_set_sideset_pins(&c, PIN_CS);
	sm_config_set_out_shift(&c, false, true, 8);	/* MSB first, autopull at 8 */
	sm_config_set_in_shift(&c, false, true, 8);	/* autopush at 8 */
	sm_config_set_clkdiv_int_frac(&c, (uint16_t)div, 0);
	if (bypass)	/* the pin as it is when IN runs, not 2 clocks before */
		hw_set_bits(&pio->input_sync_bypass, 1u << PIN_MISO);
	else
		hw_clear_bits(&pio->input_sync_bypass, 1u << PIN_MISO);
	pio_sm_set_enabled(pio, sm, false);
	pio_sm_clear_fifos(pio, sm);
	pio_sm_init(pio, sm, off, &c);
	pio_sm_set_enabled(pio, sm, true);
}

void psram_pads(int fast)
{
	int p;
	static const int pins[] = { PIN_MOSI, PIN_CS, PIN_CS + 1 };
	for (p = 0; p < 3; ++p) {
		gpio_set_slew_rate(pins[p], fast ? GPIO_SLEW_RATE_FAST : GPIO_SLEW_RATE_SLOW);
		gpio_set_drive_strength(pins[p], fast ? GPIO_DRIVE_STRENGTH_8MA : GPIO_DRIVE_STRENGTH_4MA);
	}
}

void psram_safe(void)
{
	if (sm < 0)
		return;
	start(off_safe, psram_spi_wrap, 4, 1);
	cur_period = 0;
	cur_sck = clock_get_hz(clk_sys) / 8;
	rd_max = RD_MAX;	/* (CS low 15 us: it passed all 8 MB so) */
}

/* writes at sys/2; each bit read: SCK falls, rises s-1 clocks later, the
 * bit is read s clocks after the fall, and the next fall comes p clocks
 * after the last (3 <= s < p <= 9) */
int psram_tuned(int p, int s)
{
	uint ss0 = pio_encode_sideset(2, 0), ss1 = pio_encode_sideset(2, 1), ss2 = pio_encode_sideset(2, 2);
	int db = s - 2, da = p - s - 1;
	if (sm < 0 || s < 3 || s >= p || db > 7 || da > 7)
		return -1;
	if (tuned_loaded) {
		pio_remove_program(pio, &tuned_prog, off_tuned);
		tuned_loaded = 0;
	}
	tuned_ins[0] = (uint16_t)(pio_encode_out(pio_x, 8) | ss1);	/* bits to send */
	tuned_ins[1] = (uint16_t)(pio_encode_out(pio_y, 8) | ss1);	/* bits to receive */
	tuned_ins[2] = (uint16_t)(pio_encode_jmp_x_dec(3) | ss1);
	tuned_ins[3] = (uint16_t)(pio_encode_out(pio_pins, 1) | ss0);	/* out with SCK low */
	tuned_ins[4] = (uint16_t)(pio_encode_jmp_x_dec(3) | ss2);	/* SCK high */
	tuned_ins[5] = (uint16_t)(pio_encode_jmp_not_y(0) | ss0);	/* SCK falls: first bit out */
	tuned_ins[6] = (uint16_t)(pio_encode_jmp_y_dec(7) | ss0 | pio_encode_delay((uint)(db > 0 ? db - 1 : 0)));
	tuned_ins[7] = (uint16_t)(pio_encode_nop() | ss2);			/* SCK rises */
	tuned_ins[8] = (uint16_t)(pio_encode_in(pio_pins, 1) | ss2 | pio_encode_delay((uint)da));	/* read */
	tuned_ins[9] = (uint16_t)(pio_encode_jmp_y_dec(7) | ss0 | pio_encode_delay((uint)db));	/* SCK falls */
	if (!pio_can_add_program(pio, &tuned_prog))
		return -1;
	off_tuned = pio_add_program(pio, &tuned_prog);
	tuned_loaded = 1;
	start(off_tuned, 9, 1, 1);
	cur_period = p;
	cur_sck = clock_get_hz(clk_sys) / (uint32_t)p;
	{	/* 8 us of clocks, less the 40 bits sent at 2 clocks each */
		uint32_t clocks = clock_get_hz(clk_sys) / 125000, k = (clocks - 80) / (8u * (uint32_t)p);
		rd_max = k > RD_MAX ? RD_MAX : k < 4 ? 4 : k;
	}
	return 0;
}

int psram_init(void)
{
	if (sm >= 0) {
		psram_safe();
		return 0;
	}
	if (!pio_can_add_program(pio, &psram_spi_program))
		return -1;
	off_safe = pio_add_program(pio, &psram_spi_program);
	sm = pio_claim_unused_sm(pio, false);
	if (sm < 0)
		return -1;
	pio_gpio_init(pio, PIN_MOSI);
	pio_gpio_init(pio, PIN_MISO);
	pio_gpio_init(pio, PIN_CS);
	pio_gpio_init(pio, PIN_CS + 1);
	gpio_set_pulls(PIN_MISO, false, false);
	pio_sm_set_consecutive_pindirs(pio, sm, PIN_MOSI, 1, true);
	pio_sm_set_consecutive_pindirs(pio, sm, PIN_MISO, 1, false);
	pio_sm_set_consecutive_pindirs(pio, sm, PIN_CS, 2, true);
	pio_sm_set_pins_with_mask(pio, sm, 1u << PIN_CS, 3u << PIN_CS);	/* CS high, SCK low */
	dma_tx = dma_claim_unused_channel(false);
	dma_rx = dma_claim_unused_channel(false);
	if (dma_tx < 0 || dma_rx < 0) {	/* the CPU then does it */
		if (dma_tx >= 0)
			dma_channel_unclaim((uint)dma_tx);
		if (dma_rx >= 0)
			dma_channel_unclaim((uint)dma_rx);
		dma_tx = dma_rx = -1;
	}
	psram_safe();
	sleep_us(200);		/* the chip's power-up time */
	cmd_only(0x66);		/* reset enable */
	cmd_only(0x99);		/* reset */
	sleep_us(100);
	return 0;
}

uint32_t psram_sck_hz(void) { return cur_sck; }

void psram_id(uint8_t id[8])
{
	int i;
	put8(32);
	put8(64);
	put8(0x9f);
	put8(0);
	put8(0);
	put8(0);
	for (i = 0; i < 8; ++i)
		id[i] = get8();
}

/* reads by DMA: the commands for every piece go out from cmdbuf, the
 * data comes back straight into dst; the CPU only waits */
static void read_dma(uint32_t addr, uint8_t *d, uint32_t n)
{
	while (n) {
		uint32_t nc = 0, got = 0;
		dma_channel_config c;
		while (n && nc + 7 <= CMD_MAX) {
			uint32_t k = n < rd_max ? n : rd_max;
			uint32_t to_page = PAGE - (addr & (PAGE - 1));
			if (k > to_page)
				k = to_page;
			cmdbuf[nc++] = 40;
			cmdbuf[nc++] = (uint8_t)(k * 8);
			cmdbuf[nc++] = 0x0b;
			cmdbuf[nc++] = (uint8_t)(addr >> 16);
			cmdbuf[nc++] = (uint8_t)(addr >> 8);
			cmdbuf[nc++] = (uint8_t)addr;
			cmdbuf[nc++] = 0;
			addr += k;
			n -= k;
			got += k;
		}
		c = dma_channel_get_default_config((uint)dma_rx);
		channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
		channel_config_set_read_increment(&c, false);
		channel_config_set_write_increment(&c, true);
		channel_config_set_dreq(&c, pio_get_dreq(pio, (uint)sm, false));
		dma_channel_configure((uint)dma_rx, &c, d, &pio->rxf[sm], got, false);
		c = dma_channel_get_default_config((uint)dma_tx);
		channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
		channel_config_set_read_increment(&c, true);
		channel_config_set_write_increment(&c, false);
		channel_config_set_dreq(&c, pio_get_dreq(pio, (uint)sm, true));
		dma_channel_configure((uint)dma_tx, &c, &pio->txf[sm], cmdbuf, nc, false);
		dma_start_channel_mask((1u << dma_rx) | (1u << dma_tx));
		dma_channel_wait_for_finish_blocking((uint)dma_rx);
		d += got;
	}
}

void psram_read(uint32_t addr, void *dst, uint32_t n)
{
	uint8_t *d = dst;
	if (dma_rx >= 0) {
		read_dma(addr, d, n);
		return;
	}
	while (n) {
		uint32_t k = n < rd_max ? n : rd_max, i;
		uint32_t to_page = PAGE - (addr & (PAGE - 1));
		if (k > to_page)
			k = to_page;
		put8(40);		/* 0x0B, 24 bit address, 8 dummy */
		put8((uint8_t)(k * 8));
		put8(0x0b);
		put8((uint8_t)(addr >> 16));
		put8((uint8_t)(addr >> 8));
		put8((uint8_t)addr);
		put8(0);
		for (i = 0; i < k; ++i)
			d[i] = get8();
		d += k;
		addr += k;
		n -= k;
	}
}

void psram_write(uint32_t addr, const void *src, uint32_t n)
{
	const uint8_t *s = src;
	while (n) {
		uint32_t k = n < WR_MAX ? n : WR_MAX, i;
		uint32_t to_page = PAGE - (addr & (PAGE - 1));
		if (k > to_page)
			k = to_page;
		uint32_t irq = save_and_disable_interrupts();	/* CS low no longer than it takes */
		put8((uint8_t)(32 + k * 8));
		put8(0);
		put8(0x02);
		put8((uint8_t)(addr >> 16));
		put8((uint8_t)(addr >> 8));
		put8((uint8_t)addr);
		for (i = 0; i < k; ++i)
			put8(s[i]);
		restore_interrupts(irq);
		s += k;
		addr += k;
		n -= k;
	}
	while (!pio_sm_is_tx_fifo_empty(pio, sm))
		;
	sleep_us(1);	/* the last write's bits */
}

/* ---- at boot: the timing the test found on the PicoCalc ---- */

static const char *boot_state = "not tried";

static int self_check(void)
{
	static uint32_t w[256], r[256];
	uint32_t a;
	int i;
	for (a = 0; a < 65536; a += sizeof(w)) {
		for (i = 0; i < 256; ++i)
			w[i] = (a + (uint32_t)i * 4) * 2654435761u ^ 0x5ca1ab1e;
		psram_write(a, w, sizeof(w));
	}
	for (a = 0; a < 65536; a += sizeof(r)) {
		psram_read(a, r, sizeof(r));
		for (i = 0; i < 256; ++i)
			if (r[i] != ((a + (uint32_t)i * 4) * 2654435761u ^ 0x5ca1ab1e))
				return -1;
	}
	return 0;
}

int psram_boot(void)
{
	uint8_t id[8];
	if (psram_init()) {
		boot_state = "no PIO room";
		return -1;
	}
	psram_id(id);
	if (id[0] != 0x0d) {
		boot_state = "no chip answered";
		return -1;
	}
	psram_pads(1);
	if (!psram_tuned(5, 4) && !self_check()) {
		boot_state = "30 MHz";
		return 0;
	}
	psram_pads(0);
	psram_safe();
	if (!self_check()) {
		boot_state = "18.7 MHz (30 MHz failed its check)";
		return 0;
	}
	boot_state = "failed its check: not used";
	return -1;
}

const char *psram_state(void) { return boot_state; }
