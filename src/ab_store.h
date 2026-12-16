// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef XR_AB_STORE_H
#define XR_AB_STORE_H
#include <stddef.h>
#include "transaction.h"

/* One process, one locked transaction. Source is borrowed, immutable, and
 * externally verified (signed manifest, slot label and device tree). */
struct session {
	struct mounts mounts;
	const unsigned char *source;
	uint32_t length;
	int (*authorize)(const struct image *);
	int (*overlay_ok)(char slot);
};
int ab_begin(const struct session *session);
int ab_stage(const struct image *img);
int ab_clear(void);
enum result ab_observe(struct trial *trial, const char *ticket, uint32_t now,
		       unsigned health);
void ab_end(void);

/* Internal transport. No user-supplied paths or arbitrary volume IDs. */
enum volume { PRIMARY, SECONDARY, FIT_A, FIT_B };
int media_lock(void);
void media_unlock(void);
int media_read(enum volume id, void *buf, size_t bytes);
int media_write(enum volume id, const void *buf, size_t bytes);
#endif
