#ifndef _CSID_H_
#define _CSID_H_

#define MAX_DATA_LEN 65536

#define SIDMODEL_8580 8580
#define SIDMODEL_6581 6581

#define DEFAULT_SAMPLERATE 44100
#define DEFAULT_SIDMODEL SIDMODEL_6581

extern void libcsid_init(int samplerate, int sidmodel);

extern int libcsid_load(unsigned char *buffer, int bufferlen, int subtune);

extern const char *libcsid_getauthor();
extern const char *libcsid_getinfo();
extern const char *libcsid_gettitle();

extern void libcsid_render(unsigned short *output, int numsamples);	/* mono, signed 16 bit */

/* simimod additions */
unsigned long libcsid_block_size(void);	/* C64 memory and tables */
void libcsid_use_block(void *b);	/* use this memory for them (not freed here) */
void libcsid_free(void);	/* give back the C64 memory (load takes it again); returns -1 from load if none */
void libcsid_skip(int numsamples);	/* run on without sound (seeking) */
int libcsid_subtunes(void);	/* number of subtunes in the file */
int libcsid_startsong(void);	/* default subtune, 1-based */
int libcsid_is_rsid(void);	/* RSID: may need a real C64, may not play */
int libcsid_sidmodel(void);	/* 6581 or 8580 */
int libcsid_sidcount(void);	/* 1..3 SID chips */

#endif