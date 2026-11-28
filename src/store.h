/*
 * simimod - small helpers over FatFs for whole files
 * Licence: 0BSD (see COPYING).
 */
#ifndef SM_STORE_H
#define SM_STORE_H
#include <stdint.h>
#include "ff.h"

/* read a whole file of at most max bytes into buf: 0 ok, ZW_E* error */
int store_read_into(const char *path, uint8_t *buf, uint32_t max, uint32_t *size);
/* read a whole file of at most max bytes into new heap memory */
int store_read_alloc(const char *path, uint32_t max, uint8_t **out, uint32_t *size);
/* (re)write a whole file: 0 ok.  Written under a temporary name and then
 * renamed, so a power cut leaves the old file or the new one. */
int store_write(const char *path, const void *data, uint32_t len);

#endif
