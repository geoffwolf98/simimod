/*
 * simimod - the PicoCalc's 8 MB PSRAM (on the mainboard: CS GP20, SCK
 * GP21, MOSI GP2, MISO GP3), through PIO in SPI mode.  It is not in the
 * address space: data is copied in and out.  Each command keeps CS low
 * for under 8 us (the chip's limit), so reads go 31 bytes at a time.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_PSRAM_H
#define SM_PSRAM_H
#include <stdint.h>

#define PSRAM_SIZE (8u * 1024u * 1024u)

/* 0 ok; starts with the safe timing (18.7 MHz, reading as SCK rises) */
int psram_init(void);
void psram_safe(void);
/* faster: writes at sys/2; reads p clocks a bit, each read s clocks after
 * SCK fell (3 <= s < p <= 9); 0 ok */
int psram_tuned(int p, int s);
/* the pins driving the chip: fast edges and 8 mA, or the defaults */
void psram_pads(int fast);
uint32_t psram_sck_hz(void);
void psram_id(uint8_t id[8]);	/* 0x0D (AP Memory) 0x5D (good die) ... */
void psram_read(uint32_t addr, void *dst, uint32_t n);
void psram_write(uint32_t addr, const void *src, uint32_t n);
/* at boot: fast pins, 30 MHz, checked (else 18.7 MHz, else not used); 0 ok */
int psram_boot(void);
const char *psram_state(void);

#endif
