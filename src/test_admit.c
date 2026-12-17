// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include <assert.h>
#include <libfdt.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "ab_live.c"

static void exercise(const char *file,char slot)
{
	FILE *fp=fopen(file,"rb");
	assert(fp && !fseek(fp,0,SEEK_END));
	long n=ftell(fp);
	assert(n>4096 && n<67108864);
	unsigned char *buf=malloc(n);
	rewind(fp);
	assert(buf && fread(buf,1,n,fp)==(size_t)n);
	fclose(fp);
	struct image img={.slot=slot,.bytes=n};
	assert(EVP_Digest(buf,n,img.sha,NULL,EVP_sha256(),NULL)==1);
	unsigned char pub[32],msg[192];
	size_t size=sizeof(pub);
	EVP_PKEY_CTX *gen=EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519,NULL);
	EVP_PKEY *key=NULL;
	assert(gen && EVP_PKEY_keygen_init(gen)==1 && EVP_PKEY_keygen(gen,&key)==1);
	assert(EVP_PKEY_get_raw_public_key(key,pub,&size)==1 && size==32);
	EVP_MD_CTX *ctx=EVP_MD_CTX_new();
	assert(ctx && EVP_DigestSignInit(ctx,NULL,NULL,NULL,key)==1);
	int len=snprintf((char *)msg,sizeof(msg),"gemtek,xr1710g\nab1\nxr-ab-t1\nconfig-v1\n%c\n%ld\n",slot,n);
	memcpy(msg+len,img.sha,32);
	struct permit sig;
	size=sizeof(sig.signature);
	assert(EVP_DigestSign(ctx,sig.signature,&size,msg,len+32)==1 && size==64);
	EVP_MD_CTX_free(ctx);
	EVP_PKEY_free(key);
	EVP_PKEY_CTX_free(gen);
	assert(!ab_admit(pub,&sig,&img,buf,n));
	assert(ab_admit(pub,&sig,&img,buf,n-1));
	sig.signature[63]^=1;
	assert(ab_admit(pub,&sig,&img,buf,n));
	sig.signature[63]^=1;
	pub[0]^=1;
	assert(ab_admit(pub,&sig,&img,buf,n));
	pub[0]^=1;
	img.slot=slot=='a'?'b':'a';
	assert(ab_admit(pub,&sig,&img,buf,n));
	assert(ab_check_fit(buf,n,img.slot));
	img.slot=slot;
	buf[n-1]^=1;
	assert(ab_admit(pub,&sig,&img,buf,n));
	assert(ab_check_fit(buf,n,slot));
	buf[n-1]^=1;
	int node=fdt_path_offset(buf,"/images/fdt-1");
	assert(node>0);
	fdt32_t *pos=(fdt32_t *)fdt_getprop_w(buf,node,"data-position",NULL);
	assert(pos);
	fdt32_t saved=*pos;
	*pos=cpu_to_fdt32(4096);
	assert(ab_check_fit(buf,n,slot));
	*pos=cpu_to_fdt32(0xfffff000);
	assert(ab_check_fit(buf,n,slot));
	*pos=saved;
	/* Recompute the inner hash after changing the DT slot, so the
	 * independent mount binding check, not a stale payload hash, fails. */
	void *dt=buf+fdt32_to_cpu(saved);
	int vol=fdt_path_offset(dt,"/soc/spi@1fa10000/nand@0/partitions/partition@700000/volumes/ubi-volume-fit");
	fdt32_t *id=fdt_getprop_w(dt,vol,"volid",NULL);
	assert(id && fdt32_to_cpu(*id)==(slot=='a'?6:8));
	void *hash=fdt_getprop_w(buf,fdt_subnode_offset(buf,node,"hash-2"),"value",NULL);
	fdt32_t orig=*id;
	*id=cpu_to_fdt32(0);
	assert(hash && EVP_Digest(dt,fdt_totalsize(dt),hash,NULL,EVP_sha256(),NULL)==1);
	assert(ab_check_fit(buf,n,slot));
	*id=orig;
	char *tag=fdt_getprop_w(dt,fdt_path_offset(dt,"/chosen"),"xr-slot",NULL);
	assert(tag);
	*tag=slot=='a'?'b':'a';
	assert(hash && EVP_Digest(dt,fdt_totalsize(dt),hash,NULL,EVP_sha256(),NULL)==1);
	assert(ab_check_fit(buf,n,slot));
	free(buf);
	printf("PASS %c signature, wrong slot, digest, FIT bounds, DT binding\n",slot);
}

static void args(void)
{
#define ARGS "root=/dev/fit0 ubi.block=0,fit_a fstools_overlay_name=data_a"
#define TOKEN "0123456789abcdef0123456789abcdef"
	char normal[]=ARGS, duplicate[]=ARGS " root=/dev/fit0", trial[]=ARGS " xr_trial=" TOKEN;
	assert(boot_args(normal,'a',NULL));
	assert(!boot_args(duplicate,'a',NULL));
	assert(boot_args(trial,'a',TOKEN));
	char replay[]=ARGS " xr_trial=" TOKEN, wrong[]=ARGS, legacy[]="root=/dev/fit0 ubi.block=0,fit";
	assert(!boot_args(replay,'a',NULL) && !boot_args(wrong,'b',NULL) && !boot_args(legacy,'a',NULL));
	puts("PASS boot arguments, trial ticket, duplicate and single slot rejection");
}
static bool lookup(const char *path,const char *value)
{
	return !strcmp(path,"/sys/class/ubi/ubi0_4/name") && !strcmp(value,"data_a\n");
}
static void mounts(void)
{
	char text[]="12 23 259:0 / /rom ro,relatime - squashfs /dev/root ro,errors=continue\n"
		"20 23 0:13 / /overlay rw,noatime - ubifs /dev/ubi0_4 rw,assert=read-only,ubi=0,vol=4\n"
		"23 1 0:21 / / rw,noatime - overlay overlayfs:/overlay rw,lowerdir=/,upperdir=/overlay/upper,workdir=/overlay/work,xino=off\n";
	FILE *f=fmemopen(text,strlen(text),"r");
	assert(f && mount_table(f,'a',"259:0",lookup));
	rewind(f);
	assert(!mount_table(f,'b',"259:0",lookup));
	rewind(f);
	assert(!mount_table(f,'a',"259:1",lookup));
	fclose(f);
	memcpy(strstr(text,"ubifs"),"tmpfs",5);
	f=fmemopen(text,strlen(text),"r");
	assert(f && !mount_table(f,'a',"259:0",lookup));
	fclose(f);
	puts("PASS root device, persistent overlay, wrong volume and tmpfs rejection");
}
static void external(const char *pem)
{
	FILE *f=fopen(pem,"rb");
	assert(f);
	EVP_PKEY *pk=PEM_read_PUBKEY(f,NULL,NULL,NULL);
	fclose(f);
	uint8_t pub[32];
	size_t len=sizeof(pub);
	assert(pk && EVP_PKEY_id(pk)==EVP_PKEY_ED25519 &&
	       EVP_PKEY_get_raw_public_key(pk,pub,&len)==1 && len==32);
	EVP_PKEY_free(pk);
	for (char slot='a';slot<='b';slot++) {
		struct image img={.slot=slot};
		struct permit sig;
		f=fopen(slot=='a'?"fit_a.sig":"fit_b.sig","rb");
		assert(f && fread(&sig,1,sizeof(sig),f)==sizeof(sig) && fgetc(f)==EOF);
		fclose(f);
		f=fopen(slot=='a'?"fit_a":"fit_b","rb");
		assert(f && !fseek(f,0,SEEK_END));
		long n=ftell(f);
		assert(n>=4096 && n<=67108864);
		img.bytes=n;
		rewind(f);
		unsigned char *src=malloc(n);
		assert(src && fread(src,1,n,f)==(size_t)n);
		fclose(f);
		assert(EVP_Digest(src,n,img.sha,NULL,EVP_sha256(),NULL)==1);
		assert(!ab_admit(pub,&sig,&img,src,n));
		free(src);
	}
	puts("PASS external A/B signatures and complete FIT files");
}

int main(int argc,char **argv)
{
	if (argc==2) {external(argv[1]);return 0;}
	exercise("A.fit.lab",'a');
	exercise("B.fit.lab",'b');
	args();
	mounts();
}
