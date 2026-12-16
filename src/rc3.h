/* SPDX-License-Identifier: GPL-2.0-or-later
 * Included only in the private RAM build. Never a flashable bootloader.
 */
#include <u-boot/sha256.h>
#include "rc3-private.h"

static bool rc3_digest(const void *buf, size_t len, const char *want)
{
	u8 digest[32];
	char hex[65];
	int i;

	sha256_csum_wd(buf, len, digest, CHUNKSZ_SHA256);
	for (i = 0; i < 32; i++)
		sprintf(hex + 2 * i, "%02x", digest[i]);
	return !strcmp(hex, want);
}

static bool rc3_identity(void)
{
	struct mtd_info *raw, *part;
	u8 *buf;
	size_t n = 0;
	loff_t off;
	bool ok = false;

	mtd_probe_devices();
	raw = get_mtd_device_nm("spi-nand0");
	if (IS_ERR_OR_NULL(raw))
		return false;
	part = get_mtd_device_nm("ubi");
	if (IS_ERR_OR_NULL(part))
		goto release;
	if (part->parent != raw || part->offset != 0x700000 ||
	    part->size != 0x1b700000 || raw->size != 0x20000000 ||
	    raw->erasesize != 0x20000 || raw->writesize != 2048)
		goto done;
	/* The generic mtd read command silently skips bad blocks. Do not
	 * let a logical read cross the fixed secondary boot boundary. */
	for (off = 0x400000; off < 0x700000; off += raw->erasesize)
		if (mtd_block_isbad(raw, off))
			goto done;
	buf = malloc(0x200000);
	if (!buf)
		goto done;
	ok = !mtd_read(raw, 0x400000, 0x200000, &n, buf) &&
	     n == 0x200000 && rc3_digest(buf, n, RC3_DSD);
	free(buf);
done:
	put_mtd_device(part);
release:
	put_mtd_device(raw);
	return ok;
}

static int do_xrguard(struct cmd_tbl *cmdtp, int flag, int argc, char *const argv[])
{
	if (!rc3_identity())
		return CMD_RET_FAILURE;
	puts("XR3 IDENTITY OK UBI2\n");
	return 0;
}
U_BOOT_CMD(xrguard, 1, 0, do_xrguard, "Check private RAM rescue identity", "");

static bool rc3_allow(const struct recovery_target *t, const u8 *data, u32 len)
{
	const char *arm = env_get("xr_arm");
	bool boot = current_target == TARGET_UBOOT;
	bool allowed = arm && !strcmp(arm, boot ? "slot" : "system");

	if (env_set("xr_arm", NULL) || !allowed || !rc3_identity())
		return false;
	if (boot)
		return t->backend == RECOVERY_BACKEND_MTD && t->mtd &&
		       !strcmp(t->mtd->name, "spi-nand0") && t->ofs == 0x600000 &&
		       t->limit == 0x100000 && len == 908722 &&
		       rc3_digest(data, len, "44e8911c55d3e8f2a8be1befb8a8d892047780ab46850057949a661ec2e45953");
	return current_target == TARGET_FIRMWARE && t->backend == RECOVERY_BACKEND_UBI &&
	       !strcmp(t->ubi_part, "ubi") && !strcmp(t->name, "fit") &&
	       len == 21582131 &&
	       rc3_digest(data, len, "f1dd7b6290a49e143084eb2a30d6174c80a688198c1c75660017b2d529769aa0");
}
