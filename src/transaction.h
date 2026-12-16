// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef XR_TRANSACTION_H
#define XR_TRANSACTION_H
#include <stdbool.h>
#include <stdint.h>

/* Logical fields only. Never cast U-Boot environment bytes to this type. */
struct record {
	char stable, pending, tries;
	char ticket[33];
	uint8_t sha[32];
};
struct image {
	char slot;
	uint32_t bytes;
	uint8_t sha[32];
	char ticket[33];
};
/* All operations under a single exclusive lock. Zero means success.
 * read_pair must check layout, CRC, sequence and return selected copy first.
 * commit writes only the alternate copy, preserving unrelated fields.
 * preflight verifies trusted manifest, target isolation and board geometry.
 * verify must check actual UBI status, length, FIT, hash and staged overlay.
 */
struct storage {
	int (*read_pair)(struct record pair[2]);
	int (*commit)(const struct record *next);
	int (*preflight)(const struct image *img);
	int (*install)(const struct image *img);
	int (*verify)(const struct image *img);
};
struct mounts { char running, root, overlay; bool persistent; };
enum health_bit {
	SPACE=1, BRIDGE=2, MANAGEMENT=4, SSH_OK=8, LUCI=16, RADIO_2=32,
	RADIO_5=64, RADIO_6=128, NPU_OK=256, NAS_OK=512, WIFI_PATH=1024,
	ALL_OK=2047
};
/* Elapsed seconds since boot, never wall time. External attestations
 * must be authenticated and bound to the same ticket by the caller. */
struct trial {
	struct image img;
	uint32_t first, last;
	bool tracking, finished, trial_only;
};
enum result { WAIT, CONFIRMED, ROLLBACK, UNCERTAIN };
/* A nonzero result forbids automatic retries or reset. Re-read both copies:
 * an I/O failure can still leave a fully verified trial armed. */
int stage(const struct storage *io, struct mounts m, const struct image *img);
int clear_failed(const struct storage *io, struct mounts m);
enum result observe(const struct storage *io, struct trial *t, struct mounts m,
		    const char *ticket, uint32_t now, unsigned health);
#endif
