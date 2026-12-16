// SPDX-License-Identifier: GPL-2.0-or-later
/* Run the pinned U-Boot selector against complete 16 KiB records. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <zlib.h>

#define CONFIG_ENV_SIZE 0x4000
#define ENV_SIZE (CONFIG_ENV_SIZE - 5)
#define CONFIG_IS_ENABLED(x) 0
typedef struct {
	uint32_t crc;
	unsigned char flags, data[ENV_SIZE];
} env_t;
_Static_assert(sizeof(env_t) == CONFIG_ENV_SIZE, "unexpected environment padding");
enum { ENV_INVALID, ENV_VALID, ENV_REDUND };
static struct globals { int env_valid; } state, *gd=&state;
#include "selector.h"

static env_t a, b;
static void select_copy(int expected, int fail_a, int fail_b)
{
	gd->env_valid = ENV_INVALID;
	int rc = env_check_redund((const char *)&a, fail_a, (const char *)&b, fail_b);
	assert((rc == 0) == (expected != ENV_INVALID));
	assert(gd->env_valid == expected);
}
int main(void)
{
	a.data[0] = 'a';
	b.data[0] = 'b';
	a.crc = crc32(0, a.data, ENV_SIZE);
	b.crc = crc32(0, b.data, ENV_SIZE);
	for (int i=0; i<256; ++i) {
		a.flags=i;
		b.flags=i+1;
		select_copy(ENV_REDUND,0,0);
		a.flags=i+2;
		select_copy(ENV_VALID,0,0);
	}
	a.flags=b.flags=7;
	select_copy(ENV_VALID,0,0);
	select_copy(ENV_REDUND,1,0);
	select_copy(ENV_VALID,0,1);
	select_copy(ENV_INVALID,1,1);
	a.data[ENV_SIZE-1]^=1;
	select_copy(ENV_REDUND,0,0);
	b.data[0]^=1;
	select_copy(ENV_INVALID,0,0);
	a.data[ENV_SIZE-1]^=1;
	select_copy(ENV_VALID,0,0);
	/* The serial itself is outside the data CRC. */
	b.data[0]^=1;
	b.flags^=128;
	select_copy(ENV_REDUND,0,0);
	puts("PASS 512 adjacent serial pairs, ties, read faults, CRC and flag corruption");
}
