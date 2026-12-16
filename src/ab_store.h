// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef XR_AB_STORE_H
#define XR_AB_STORE_H
#include <stddef.h>
#include "ab_admit.h"

/* One process, one locked transaction. Source is borrowed, immutable, and
 * checked against an independent /rom key by the UBI transport. */
struct session {
	struct mounts mounts;
	const unsigned char *source;
	uint32_t length;
	int (*authorize)(const struct image *);
	int (*overlay_ok)(char slot);
	const struct permit *permit;
};
int ab_begin(const struct session *session);
int ab_stage(const struct image *img);
int ab_clear(void);
enum result ab_observe(struct trial *trial, const char *ticket, uint32_t now,
		       unsigned health);
bool ab_consumed(const struct image *img);
void ab_end(void);

/* Internal transport. No user-supplied paths or arbitrary volume IDs. */
enum volume { PRIMARY, SECONDARY, FIT_A, FIT_B };
int media_lock(void);
int media_fit_size(struct image *img);
int media_running(char slot,const char *ticket);
int media_authorize(const struct permit *permit,const struct image *img,
		    const unsigned char *src,size_t length);
void media_unlock(void);
int media_read(enum volume id, void *buf, size_t bytes);
int media_write(enum volume id, const void *buf, size_t bytes);
#endif
