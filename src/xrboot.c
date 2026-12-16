// SPDX-License-Identifier: GPL-2.0-or-later
/* Lab overlay for XR1710G. Only the runtime environment may be saved.
 * No automatic registration as bootcmd. See README for deployment gates.
 */
#ifndef XR_HOST_TEST
#include <asm/global_data.h>
#include <command.h>
#include <env.h>
#include <linux/string.h>
#include <cli.h>
#include <image.h>
#include <u-boot/sha256.h>
#include <ubi_uboot.h>
DECLARE_GLOBAL_DATA_PTR;
#endif

static int match(const char *key, const char *expected)
{
	const char *s = env_get(key);

	return s && !strcmp(s, expected);
}

static int valid_env(void)
{
	return gd->env_valid == ENV_VALID || gd->env_valid == ENV_REDUND;
}

static int hex_ok(const char *s, int len)
{
	int i;

	if (!s || strlen(s) != (size_t)len)
		return 0;
	for (i = 0; i < len; i++)
		if (!strchr("0123456789abcdef", s[i]))
			return 0;
	return 1;
}

/* Overwrite both copies before handing control to an unconfirmed kernel.
 * Do not retain any pointers into the environment across reloads.
 */
static int consume(const char *stable, const char *other,
		   const char *ticket, const char *sha)
{
	int i, next;

	if (env_set("xr_tries", "0"))
		return 0;
	for (i = 0; i < 2; i++) {
		next = gd->env_valid == ENV_VALID ? ENV_REDUND : ENV_VALID;
		if (env_save() || env_reload() || gd->env_valid != next ||
		    !match("xr_layout", "ab1") || !match("xr_confirmed", stable) ||
		    !match("xr_pending", other) || !match("xr_tries", "0") ||
		    !match("xr_ticket", ticket) || !match("xr_sha256", sha))
			return 0;
	}
	return 1;
}

#define CONSOLE "console=ttyS0,115200 earlycon "
#define ARGS(s) CONSOLE "ubi.block=0,fit_" s " root=/dev/fit0 rootwait fstools_overlay_name=data_" s

static int volume_ok(long long bytes, int damaged, const char *vol)
{
	return !damaged && bytes >= 4096 &&
		bytes <= (!strcmp(vol, "fit") ? 32LL : 64LL) * 1024 * 1024;
}

static int label_ok(const char *vol, const char *label, int n)
{
	const char *want = !strcmp(vol, "fit_a") ? "OpenWrt XR1710G-LAB-A" :
		!strcmp(vol, "fit_b") ? "OpenWrt XR1710G-LAB-B" :
		"OpenWrt XR1710G-RAM-DIAG";

	return label && n == (int)strlen(want) + 1 && !memcmp(label, want, n);
}

static int digest_matches(const unsigned char *digest, const char *sha)
{
	static const char alphabet[] = "0123456789abcdef";
	int i;

	if (!hex_ok(sha, 64))
		return 0;
	for (i = 0; i < 32; i++)
		if (sha[2*i] != alphabet[digest[i] >> 4] ||
		    sha[2*i+1] != alphabet[digest[i] & 15])
			return 0;
	return 1;
}

#ifndef XR_HOST_TEST
static int read_fit(const char *name, const char *sha)
{
	void *image = (void *)0x81800000UL;
	struct ubi_volume *vol;
	const char *label;
	int node, len;

	if (run_command("ubi part ubi", 0))
		return 1;
	vol = ubi_find_volume(name);
	if (!vol || !volume_ok(vol->used_bytes, vol->corrupted ||
			       vol->updating || vol->upd_marker, name))
		return 1;
	if (ubi_volume_read(name, image, 0, vol->used_bytes))
		return 1;
	if (sha) {
		unsigned char digest[32];

		sha256_csum_wd(image, vol->used_bytes, digest, CHUNKSZ_SHA256);
		if (!digest_matches(digest, sha))
			return 1;
	}
	if (fit_check_format(image, vol->used_bytes))
		return 1;
	node = fdt_path_offset(image, "/configurations/config-1");
	if (node < 0)
		return 1;
	label = fdt_getprop(image, node, "description", &len);
	return !label_ok(name, label, len);
}
#endif

/* Literal boot commands only. A successful Linux boot never returns. */
static void launch(const char *slot, const char *ticket, const char *sha)
{
	char args[256];
	const char *volume, *base;

	if (!strcmp(slot, "a")) {
		base = ARGS("a");
		volume = "fit_a";
	} else if (!strcmp(slot, "b")) {
		base = ARGS("b");
		volume = "fit_b";
	} else {
		base = CONSOLE "rdinit=/init";
		volume = "fit";
	}
	if (ticket)
		snprintf(args, sizeof(args), "%s xr_trial=%s airoha_wdt.trial_arm=1 watchdog.open_timeout=90", base, ticket);
	else
		snprintf(args, sizeof(args), "%s", base);
	if (!env_set("bootargs", args) && !read_fit(volume, sha))
		run_command("bootm 0x81800000#config-1", 0);
}

static int xr_boot(void)
{
	char ticket[33], sha[65];
	const char *stable, *other;

	if (run_command("ubi part ubi", 0))
		return 1;
	if (!valid_env() || !match("xr_layout", "ab1"))
		goto rescue;
	if (match("xr_confirmed", "a")) {
		stable = "a";
		other = "b";
	} else if (match("xr_confirmed", "b")) {
		stable = "b";
		other = "a";
	} else {
		goto rescue;
	}
	if (match("xr_pending", other) && match("xr_tries", "1") &&
	    hex_ok(env_get("xr_ticket"), 32) && hex_ok(env_get("xr_sha256"), 64)) {
		memcpy(ticket, env_get("xr_ticket"), sizeof(ticket));
		memcpy(sha, env_get("xr_sha256"), sizeof(sha));
		if (consume(stable, other, ticket, sha))
			launch(other, ticket, sha);
	}
	launch(stable, NULL, NULL);
rescue:
	launch("r", NULL, NULL);
	return 1;
}

#ifndef XR_HOST_TEST
static int do_xrboot(struct cmd_tbl *cmdtp, int flag, int argc, char *const argv[])
{
	return xr_boot();
}
U_BOOT_CMD(xrboot, 1, 0, do_xrboot, "XR1710G A/B lab boot (may save environment)", "");
#endif
