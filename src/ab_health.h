// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef XR_HEALTH_H
#define XR_HEALTH_H
#include "ab_store.h"
#include <openssl/evp.h>
/* Signed only after all remote probes pass. No partial or unsigned replies. */
struct challenge {
	unsigned char tag[12], slot, ticket[32], digest[32], nonce[32];
};
struct gate {
	struct trial trial;
	struct challenge challenge;
	uint64_t issued, sampled, fed, since;
	unsigned left, errors, last_mask;
	bool pending, baseline, local_mode;
};
int health_request(struct gate *g, struct challenge *out);
enum result health_sample(struct gate *g, const unsigned char sig[64]);
enum result health_sample_local(struct gate *g, bool force_confirm);
unsigned health_probe_now(unsigned *wdt_left, bool require_trial_arm);
#endif
