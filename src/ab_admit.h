// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef XR_AB_ADMIT_H
#define XR_AB_ADMIT_H
#include "transaction.h"
#include <stddef.h>

/* Fixed wire format. Public key is obtained independently from /rom. */
struct permit { uint8_t signature[64]; };
int ab_admit(const uint8_t key[32], const struct permit *sig,
	     const struct image *img, const unsigned char *src, size_t len);
int ab_check_fit(const unsigned char *src, size_t len, char slot);
int ab_config(int etc,int upper,bool create);
int ab_live(char slot, const char *ticket);
#endif
