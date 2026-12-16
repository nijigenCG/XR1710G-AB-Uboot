// SPDX-License-Identifier: GPL-2.0-or-later
/* Compile the RAM build's erase gate with synthetic NAND and real hashes. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/sha.h>
typedef unsigned char u8;
typedef unsigned int u32;
#define CHUNKSZ_SHA256 65536
#define sha256_csum_wd(buf,n,out,chunk) SHA256(buf,n,out)
#define IS_ERR_OR_NULL(p) (!(p))
#define mtd_probe_devices() ((void)0)
#define put_mtd_device(x) ((void)0)
#define CMD_RET_FAILURE 1
#define U_BOOT_CMD(...)
struct cmd_tbl;
struct mtd_info {
	const char *name;
	struct mtd_info *parent;
	size_t offset, size, erasesize, writesize;
};
static struct mtd_info raw={"spi-nand0",NULL,0,0x20000000,0x20000,2048};
static struct mtd_info ubi={"ubi",&raw,0x700000,0x1b700000,0,0};
static struct mtd_info *get_mtd_device_nm(const char *n)
{
	return !strcmp(n,raw.name)?&raw:!strcmp(n,ubi.name)?&ubi:NULL;
}
static int bad, damaged;
static int mtd_block_isbad(struct mtd_info *m,loff_t off)
{
	return bad && off==0x6e0000;
}
static int mtd_read(struct mtd_info *m,loff_t off,size_t n,size_t *done,u8 *p)
{
	assert(m==&raw && off==0x400000 && n==0x200000);
	memset(p,damaged,n);
	*done=n;
	return 0;
}
static const char *arm;
static const char *env_get(const char *key) { return arm; }
static int env_set(const char *key,const char *v) { arm=v; return 0; }
enum { TARGET_FIRMWARE, TARGET_UBOOT };
enum { RECOVERY_BACKEND_MTD, RECOVERY_BACKEND_UBI };
static int current_target;
struct recovery_target {
	int backend;
	const char *name,*ubi_part;
	struct mtd_info *mtd;
	size_t ofs,limit;
};
#define RC3_DSD "5647f05ec18958947d32874eeb788fa396a05d0bab7c1b71f112ceb7e9b31eee"
#include "guard.h"
int main(int argc,char **argv)
{
	assert(argc==3 && !do_xrguard(NULL,0,0,NULL));
	bad=1;
	assert(!rc3_identity());
	bad=0;
	damaged=1;
	assert(!rc3_identity());
	damaged=0;
	ubi.offset++;
	assert(!rc3_identity());
	ubi.offset--;
	for (int boot=0;boot<=1;boot++) {
		struct recovery_target t=boot?
			(struct recovery_target){RECOVERY_BACKEND_MTD,NULL,NULL,&raw,0x600000,0x100000}:
			(struct recovery_target){RECOVERY_BACKEND_UBI,"fit","ubi",NULL,0,0};
		const char *want=boot?"slot":"system";
		size_t n=boot?908722:21582131;
		FILE *f=fopen(argv[1+boot],"rb");
		u8 *p=malloc(n);
		assert(f && p && fread(p,1,n,f)==n && fgetc(f)==EOF);
		fclose(f);
		current_target=boot;
		arm=boot?"system":"slot";
		assert(!rc3_allow(&t,p,n) && !arm);
		arm=want;
		assert(rc3_allow(&t,p,n) && !arm);
		assert(!rc3_allow(&t,p,n));
		arm=want;
		assert(!rc3_allow(&t,p,n-1));
		arm=want;
		p[n-1]^=1;
		assert(!rc3_allow(&t,p,n));
		p[n-1]^=1;
		arm=want;
		if (boot) t.ofs=0; else t.ubi_part="ubi1.5";
		assert(!rc3_allow(&t,p,n));
		free(p);
	}
	puts("PASS RC3 device geometry, bad block, DSD, one-shot target and image digests");
}
