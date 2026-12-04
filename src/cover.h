/*
 * simimod - cover art for .MP3 and .FLAC (and any recording, from its
 * folder)
 *
 * Looks for a JPEG: in an MP3's ID3v2 tag (APIC, or PIC in v2.2), in a
 * FLAC's PICTURE block, else cover.jpg, folder.jpg, front.jpg or
 * album.jpg beside the file.  The front cover is preferred where a file
 * has several.  It is decoded with TJpgDec (ChaN), scaled down to fit a
 * box keeping its shape, and dithered to RGB332 for the screen's
 * picture overlay.  PNG and progressive JPEG are not shown.
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_COVER_H
#define SM_COVER_H
#include <stdint.h>
#include <stddef.h>

typedef struct cover_io {
	int (*open)(void *ctx, const char *path);	/* 0 ok */
	size_t (*read)(void *ctx, void *dst, size_t n);
	int (*seek)(void *ctx, uint32_t off);	/* from the start; 0 ok */
	void (*close)(void *ctx);
	void *ctx;
} cover_io_t;

enum { COVER_MP3, COVER_FLAC, COVER_OTHER };

/* the cover for the file at path (in folder dir) into px, box * box
 * bytes of RGB332, the picture w by h at its top left; 0 if found and
 * decoded, and where from ("in the file", "cover.jpg"...) */
int cover_load(const cover_io_t *io, const char *path, const char *dir, int kind, int box, uint8_t *px, int *w,
	       int *h, const char **from);

#endif
