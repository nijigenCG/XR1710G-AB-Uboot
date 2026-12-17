// SPDX-License-Identifier: GPL-2.0-or-later
/* Offline unit tests for ab_cli tar parser and autonomous local health gate. */
#define _GNU_SOURCE
#include "ab_health.c"
#define XR_CLI_TEST
#include "ab_cli.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

/* Minimal storage stub for local_mode health gate tests */
static struct raw_env env[2];
static unsigned char *candidate;
static size_t capacity;
static int writes, held;
static enum volume allowed;
static const char base[] = "bootcmd=xrboot\0xr_layout=ab1\0xr_confirmed=a\0";

static void seal(struct raw_env *e)
{
	uint32_t crc = crc32(0, (const unsigned char *)e->data, sizeof(e->data));
	for (int i = 0; i < 4; i++) e->crc[i] = crc >> (8 * i);
}

int media_lock(void) { assert(!held); held = 1; return 0; }
void media_unlock(void) { assert(held); held = 0; }
int media_running(char slot, const char *ticket) { (void)slot; (void)ticket; return 0; }
int media_authorize(const struct permit *p, const struct image *i, const unsigned char *s, size_t n)
{ (void)p; (void)i; (void)s; (void)n; return 0; }
int media_fit_size(struct image *img) { img->bytes = capacity; return 0; }
int media_reset_data_vol(char slot) { (void)slot; return 0; }
int media_data_vol_ok(char slot) { (void)slot; return 0; }
int media_fit_info(char slot, long long *b, bool *c, bool *u)
{ (void)slot; if (b) *b = 0; if (c) *c = false; if (u) *u = false; return 0; }
int media_read_fit_head(char slot, unsigned char buf[4096]) { (void)slot; memset(buf, 0, 4096); return 0; }

int media_read(enum volume id, void *buf, size_t n)
{
	assert(held);
	if (id == allowed) {
		assert(n == capacity);
		memcpy(buf, candidate, n);
	} else {
		assert(id <= SECONDARY && n == ENV_BYTES);
		memcpy(buf, &env[id], n);
	}
	return 0;
}

int media_write(enum volume id, const void *buf, size_t n)
{
	assert(held);
	writes++;
	assert(id <= SECONDARY && n == ENV_BYTES);
	memcpy(&env[id], buf, n);
	return 0;
}

static int ok_auth(const struct image *img) { (void)img; return 0; }
static int ok_ov(char slot) { (void)slot; return 0; }

static void write_tar_entry(FILE *f, const char *name, const void *data, size_t len)
{
	unsigned char hdr[512] = {0};
	snprintf((char *)hdr, 100, "%s", name);
	snprintf((char *)hdr + 100, 8, "%07o", 0644);
	snprintf((char *)hdr + 108, 8, "%07o", 0);
	snprintf((char *)hdr + 116, 8, "%07o", 0);
	snprintf((char *)hdr + 124, 12, "%011llo", (unsigned long long)len);
	snprintf((char *)hdr + 136, 12, "%011o", 0);
	memset(hdr + 148, ' ', 8);
	hdr[156] = '0';
	memcpy(hdr + 257, "ustar", 6);
	memcpy(hdr + 263, "00", 2);
	unsigned sum = 0;
	for (int i = 0; i < 512; i++) sum += hdr[i];
	snprintf((char *)hdr + 148, 8, "%06o", sum);
	hdr[155] = ' ';
	assert(fwrite(hdr, 1, 512, f) == 512);
	if (len) assert(fwrite(data, 1, len, f) == len);
	size_t pad = (512 - (len & 511)) & 511;
	unsigned char z[512] = {0};
	if (pad) assert(fwrite(z, 1, pad, f) == pad);
}

static void finish_tar(FILE *f)
{
	unsigned char z[1024] = {0};
	assert(fwrite(z, 1, sizeof(z), f) == sizeof(z));
}

static void test_tar_bundle(void)
{
	unsigned char fa[4096], fb[8192], sa[64], sb[64];
	memset(fa, 0xaa, sizeof(fa));
	memset(fb, 0xbb, sizeof(fb));
	memset(sa, 0x11, sizeof(sa));
	memset(sb, 0x22, sizeof(sb));
	const char *man = "{\"version\":\"20261217-ab1\"}";

	FILE *f = fopen("good.tar", "wb");
	assert(f);
	write_tar_entry(f, "./manifest.json", man, strlen(man));
	write_tar_entry(f, "./fit_a", fa, sizeof(fa));
	write_tar_entry(f, "fit_a.sig", sa, sizeof(sa));
	write_tar_entry(f, "fit_b", fb, sizeof(fb));
	write_tar_entry(f, "./fit_b.sig", sb, sizeof(sb));
	finish_tar(f);
	fclose(f);

	struct bundle b;
	char err[128];
	assert(!load_bundle_tar("good.tar", 'a', &b, err, sizeof(err)));
	assert(b.fit_len == sizeof(fa) && !memcmp(b.fit, fa, sizeof(fa)));
	assert(!memcmp(b.permit.signature, sa, 64));
	assert(b.has_manifest && !strcmp(b.manifest, man));
	bundle_free(&b);

	assert(!load_bundle_tar("good.tar", 'b', &b, err, sizeof(err)));
	assert(b.fit_len == sizeof(fb) && !memcmp(b.fit, fb, sizeof(fb)));
	assert(!memcmp(b.permit.signature, sb, 64));
	assert(b.has_manifest);
	bundle_free(&b);

	/* Missing signature */
	f = fopen("nosig.tar", "wb");
	write_tar_entry(f, "fit_b", fb, sizeof(fb));
	finish_tar(f);
	fclose(f);
	assert(load_bundle_tar("nosig.tar", 'b', &b, err, sizeof(err)) < 0);

	/* Bad sig size */
	f = fopen("badsig.tar", "wb");
	write_tar_entry(f, "fit_b", fb, sizeof(fb));
	write_tar_entry(f, "fit_b.sig", sb, 63);
	finish_tar(f);
	fclose(f);
	assert(load_bundle_tar("badsig.tar", 'b', &b, err, sizeof(err)) < 0);

	/* Corrupt checksum */
	f = fopen("good.tar", "r+b");
	assert(f && !fseek(f, 10, SEEK_SET));
	fputc('Z', f);
	fclose(f);
	assert(load_bundle_tar("good.tar", 'b', &b, err, sizeof(err)) < 0);

	unlink("good.tar");
	unlink("nosig.tar");
	unlink("badsig.tar");
	puts("PASS tar bundle parser (valid, ./ prefix, manifest, missing/bad sig, corrupt checksum)");
}

static void setup_consumed_trial(struct image *img)
{
	allowed = FIT_B;
	capacity = 4096;
	candidate = malloc(capacity);
	memset(candidate, 0x5a, capacity);
	*img = (struct image){.slot = 'b', .bytes = capacity,
		.ticket = "0123456789abcdef0123456789abcdef"};
	assert(EVP_Digest(candidate, capacity, img->sha, NULL, EVP_sha256(), NULL) == 1);

	memset(env, 0, sizeof(env));
	memcpy(env[0].data, base, sizeof(base));
	env[0].serial = 10;
	seal(&env[0]);
	struct record rec = {.stable = 'a', .pending = 'b', .tries = '0'};
	memcpy(rec.ticket, img->ticket, 33);
	memcpy(rec.sha, img->sha, 32);
	struct raw_env e1, e2;
	assert(!env_next(&env[0], &rec, &e1));
	assert(!env_next(&e1, &rec, &e2));
	env[0] = e1;
	env[1] = e2;
	writes = 0;
}

static void test_local_auto_health(void)
{
	struct image img;
	setup_consumed_trial(&img);
	struct session s = {.mounts = {'b', 'b', 'b', true},
			    .authorize = ok_auth, .overlay_ok = ok_ov};

	/* Missing each individual required bit must NOT confirm */
	const unsigned bits[] = {SPACE, BRIDGE, NPU_OK, MANAGEMENT, SSH_OK, LUCI};
	for (unsigned k = 0; k < 6; k++) {
		assert(!ab_begin(&s));
		struct gate g = {.trial = {.img = img}, .local_mode = true};
		enum result rc = WAIT;
		unsigned degraded = AUTO_LOCAL_OK & ~bits[k];
		for (unsigned i = 1; i < 180 && rc == WAIT; i++)
			rc = sample(&g, (uint64_t)i * 1000, 24 - i % 5, degraded, NULL, NULL);
		assert(rc == WAIT && writes == 0);
		assert(sample(&g, 180000, 24, degraded, NULL, NULL) == ROLLBACK);
		ab_end();
	}

	/* Full AUTO_LOCAL_OK with transient drop at i=30 must reset timer and confirm at i=91 */
	assert(!ab_begin(&s));
	struct gate g = {.trial = {.img = img}, .local_mode = true};
	enum result rc = WAIT;
	unsigned confirmed_at = 0;
	for (unsigned i = 1; i < 180 && rc == WAIT; i++) {
		unsigned mask = (i == 30) ? (AUTO_LOCAL_OK & ~LUCI) : AUTO_LOCAL_OK;
		rc = sample(&g, (uint64_t)i * 1000, 24 - i % 5, mask, NULL, NULL);
		if (rc == CONFIRMED) confirmed_at = i;
	}
	assert(rc == CONFIRMED && confirmed_at == 91 && writes == 2);
	struct record pair[2];
	assert(env_pair(env, pair) >= 0 && pair[0].stable == 'b' && pair[1].stable == 'b' &&
	       !pair[0].pending && !pair[1].pending);
	ab_end();
	free(candidate);
	puts("PASS local auto health gate (all 6 required bits, transient reset, mirrored promotion)");
}

int main(void)
{
	test_tar_bundle();
	test_local_auto_health();
	return 0;
}
