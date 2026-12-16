// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef XR_AB_ENV_H
#define XR_AB_ENV_H
#include "transaction.h"
#define ENV_BYTES 16384
struct raw_env { uint8_t crc[4], serial; char data[ENV_BYTES-5]; };
_Static_assert(sizeof(struct raw_env)==ENV_BYTES, "environment geometry");
int env_pair(const struct raw_env raw[2], struct record pair[2]);
int env_next(const struct raw_env *current, const struct record *next,
	     struct raw_env *out);
#endif
