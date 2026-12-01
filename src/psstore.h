/*
 * simimod - libxmp's samples in memory the CPU cannot read directly (the
 * PicoCalc's PSRAM)
 *
 * Each sample gets a pointer that is not memory: base + where it is in
 * the device.  libxmp's mixer sees that (psstore_external) and fetches
 * what it is about to read into a window (psstore_fetch).  Small samples
 * stay in RAM while a budget lasts: drums and short loops are read most.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_PSSTORE_H
#define SM_PSSTORE_H
#include <stdint.h>

typedef struct ps_dev {
	void (*write)(uint32_t addr, const void *src, uint32_t n);
	void (*read)(uint32_t addr, void *dst, uint32_t n);
	uint32_t size;		/* bytes */
	uintptr_t base;		/* where its pointers start: not memory */
	uint32_t keep_small;	/* samples up to this many bytes stay in RAM... */
	uint32_t ram_budget;	/* ...while this lasts */
} ps_dev_t;

void psstore_begin(const ps_dev_t *dev);	/* a new module: all of it free */
void *psstore_put(const void *block, int len);	/* NULL: keep it in RAM */
void *psstore_open(int len);			/* or in pieces */
int psstore_write(const void *p, int n);
int psstore_close(void);
int psstore_owns(const void *p);
void psstore_fetch(const void *src, void *dst, int n);
uint32_t psstore_used(void);		/* bytes of samples there */
uint32_t psstore_in_ram(void);		/* bytes kept in RAM */

#endif
