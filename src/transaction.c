// SPDX-License-Identifier: GPL-2.0-or-later
#include "transaction.h"
#include <string.h>

static bool mounted(struct mounts m, char slot)
{
	return (slot == 'a' || slot == 'b') && m.running == slot &&
	       m.root == slot && m.overlay == slot && m.persistent;
}

static bool valid(const struct image *img)
{
	return (img->slot == 'a' || img->slot == 'b') &&
	       img->bytes >= 4096 && img->bytes <= 64u * 1024 * 1024 &&
	       !img->ticket[32] && strspn(img->ticket, "0123456789abcdef") == 32 &&
	       memcmp(img->sha, (uint8_t[32]){0}, 32);
}

static bool same(const struct record *a, const struct record *b)
{
	return a->stable == b->stable && a->pending == b->pending &&
	       a->tries == b->tries && !memcmp(a->ticket, b->ticket, 33) &&
	       !memcmp(a->sha, b->sha, 32);
}

static bool agreed(const struct storage *io, struct record pair[2])
{
	return !io->read_pair(pair) && same(pair, pair + 1);
}

/* A failed write may already be durable. Never retry blindly. */
static int transition(const struct storage *io, const struct record *old,
		      const struct record *next, bool mirror)
{
	struct record pair[2];

	if (!agreed(io, pair) || !same(pair, old) || io->commit(next) ||
	    io->read_pair(pair) || !same(pair, next) || !same(pair + 1, old))
		return -1;
	if (mirror && (io->commit(next) || !agreed(io, pair) || !same(pair, next)))
		return -1;
	return 0;
}

int stage(const struct storage *io, struct mounts m, const struct image *img)
{
	struct record pair[2], clean = {.stable=m.running}, next = clean;

	if (!valid(img) || !mounted(m, m.running) || m.running == img->slot ||
	    !agreed(io, pair) || !same(pair, &clean) || io->preflight(img) ||
	    io->install(img) || io->verify(img))
		return -1;
	next.pending = img->slot;
	next.tries = '1';
	memcpy(next.ticket, img->ticket, 33);
	memcpy(next.sha, img->sha, 32);
	/* Keep the other copy clean until xrboot consumes the trial. */
	return transition(io, &clean, &next, false);
}

int clear_failed(const struct storage *io, struct mounts m)
{
	struct record pair[2], clean = {.stable=m.running};

	if (!agreed(io, pair) || !mounted(m, pair->stable) ||
	    pair->pending != (m.running == 'a' ? 'b' : 'a') || pair->tries != '0')
		return -1;
	return transition(io, pair, &clean, true);
}

enum result observe(const struct storage *io, struct trial *t, struct mounts m,
		    const char *ticket, uint32_t now, unsigned health)
{
	const struct image *img = &t->img;
	struct record pair[2], clean = {.stable=img->slot};

	if (t->finished)
		return UNCERTAIN;
	if (now >= 180 || now < t->last || !valid(img) || !mounted(m, img->slot) ||
	    !ticket || strcmp(ticket, img->ticket)) {
		t->finished = true;
		return ROLLBACK;
	}
	if (health != ALL_OK || now - t->last > 5)
		t->tracking = false;
	t->last = now;
	if (health != ALL_OK || t->trial_only)
		return WAIT;
	if (!t->tracking) {
		t->tracking = true;
		t->first = now;
	}
	if (now - t->first < 60)
		return WAIT;
	t->finished = true;
	if (!agreed(io, pair) || pair->stable != (img->slot == 'a' ? 'b' : 'a') ||
	    pair->pending != img->slot || pair->tries != '0' ||
	    memcmp(pair->ticket, img->ticket, 33) || memcmp(pair->sha, img->sha, 32) ||
	    io->verify(img))
		return ROLLBACK;
	return transition(io, pair, &clean, true) ? UNCERTAIN : CONFIRMED;
}
