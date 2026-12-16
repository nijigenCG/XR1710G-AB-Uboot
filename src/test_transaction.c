// SPDX-License-Identifier: GPL-2.0-or-later
/* Exercise the Linux transaction and actual xrboot decision across resets.
 * Storage is a scratch regular file and two RAM environment copies. */
#define XR_HOST_TEST
#include "transaction.h"
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <openssl/evp.h>

enum { ENV_INVALID, ENV_VALID, ENV_REDUND };
static struct globals { int env_valid; } g, *gd=&g;
static struct record disk[2], ram;
static int writes, cut, installs, broken, after_write;
static FILE *source, *volume;
static struct image image;
static struct mounts old, candidate;
static jmp_buf reset;
static char loaded, args[256];

static int read_pair(struct record p[2])
{
	p[0]=disk[g.env_valid-1];
	p[1]=disk[2-g.env_valid];
	return 0;
}
static int commit(const struct record *r)
{
	if (++writes == cut) return -1;
	disk[2-g.env_valid]=*r;
	g.env_valid=3-g.env_valid;
	return writes==after_write ? -1 : 0;
}
static const char *env_get(const char *key)
{
	if (!strcmp(key,"xr_sha256")) {
		static char sha[65];
		for (int i=0;i<32;i++) sprintf(sha+2*i,"%02x",ram.sha[i]);
		return sha;
	}
	if (!strcmp(key,"xr_layout")) return "ab1";
	if (!strcmp(key,"xr_ticket")) return ram.ticket;
	char c=!strcmp(key,"xr_confirmed") ? ram.stable :
	       !strcmp(key,"xr_pending") ? ram.pending : ram.tries;
	static char value[2];
	value[0]=c;
	return value;
}
static int env_set(const char *key,const char *value)
{
	if (!strcmp(key,"bootargs")) {
		assert(strlen(value)<sizeof(args));
		strcpy(args,value);
	} else {
		assert(!strcmp(key,"xr_tries") && !strcmp(value,"0"));
		ram.tries='0';
	}
	return 0;
}
static int env_save(void) { return commit(&ram); }
static int env_reload(void) { ram=disk[g.env_valid-1]; return 0; }
static int digest_matches(const unsigned char *, const char *);
static uint32_t digest(FILE *, uint8_t [32]);
static int read_fit(const char *name, const char *expected)
{
	loaded=!strcmp(name,"fit_a")?'a':!strcmp(name,"fit_b")?'b':'r';
	if (expected) {
		uint8_t hash[32];
		digest(volume,hash);
		return !digest_matches(hash,expected);
	}
	return 0;
}
static int run_command(const char *cmd,int flags)
{
	assert(!flags);
	if (!strcmp(cmd,"ubi part ubi")) return 0;
	assert(!strcmp(cmd,"bootm 0x81800000#config-1"));
	longjmp(reset,1);
}
#include "xrboot.c"

static void boot(char expected, bool trial)
{
	env_reload();
	if (!setjmp(reset)) { xr_boot(); assert(0); }
	assert(loaded==expected);
	assert(!!strstr(args,"xr_trial=")==trial);
	if (trial) assert(strstr(args,image.ticket));
}
static uint32_t digest(FILE *f, uint8_t out[32])
{
	unsigned char buf[65536];
	size_t n;
	uint32_t total=0;
	EVP_MD_CTX *ctx=EVP_MD_CTX_new();
	assert(ctx && EVP_DigestInit_ex(ctx,EVP_sha256(),NULL));
	rewind(f);
	while ((n=fread(buf,1,sizeof(buf),f))) {
		assert(EVP_DigestUpdate(ctx,buf,n));
		total+=n;
	}
	assert(feof(f) && !ferror(f) && EVP_DigestFinal_ex(ctx,out,NULL));
	EVP_MD_CTX_free(ctx);
	return total;
}
static int preflight(const struct image *i)
{
	return broken==1 || i->slot!=image.slot || i->bytes!=image.bytes ||
	       memcmp(i->sha,image.sha,32);
}
static int install(const struct image *i)
{
	unsigned char buf[65536];
	size_t n;
	assert(i->slot!=old.running);
	installs++;
	if (volume) fclose(volume);
	volume=fopen("inactive.tmp","w+b");
	assert(volume);
	rewind(source);
	while ((n=fread(buf,1,sizeof(buf),source))) {
		if (broken==3) buf[0]^=1;
		assert(fwrite(buf,1,n,volume)==n);
		if (broken==2) return -1;
	}
	return fflush(volume);
}
static int verify(const struct image *i)
{
	uint8_t hash[32];
	return broken==4 || digest(volume,hash)!=i->bytes || memcmp(hash,i->sha,32);
}
static const struct storage io={read_pair,commit,preflight,install,verify};
static void init(void)
{
	writes=cut=installs=broken=after_write=0;
	g.env_valid=ENV_VALID;
	disk[0]=disk[1]=(struct record){.stable=old.running};
}
static enum result healthy(struct trial *t)
{
	for (unsigned n=0;n<60;n+=5)
		assert(observe(&io,t,candidate,image.ticket,n,ALL_OK)==WAIT);
	return observe(&io,t,candidate,image.ticket,60,ALL_OK);
}
static void exercise(char target,const char *file)
{
	char stable=target=='a'?'b':'a';
	old=(struct mounts){stable,stable,stable,true};
	candidate=(struct mounts){target,target,target,true};
	source=fopen(file,"rb");
	assert(source);
	image=(struct image){.slot=target,.ticket="0123456789abcdef0123456789abcdef"};
	image.bytes=digest(source,image.sha);
	init();
	assert(stage(&io,candidate,&image) && !installs);
	struct mounts bad=old;
	bad.overlay=target;
	assert(stage(&io,bad,&image) && !installs);
	disk[1].stable=target;
	assert(stage(&io,old,&image) && !installs);
	for (int f=1;f<=4;f++) {
		init(); broken=f;
		assert(stage(&io,old,&image) && !writes);
		boot(stable,false);
	}
	for (int f=1;f<=5;f++) {
		init(); cut=f;
		int rc=stage(&io,old,&image);
		assert((rc!=0)==(f==1));
		if (f<=3) { boot(stable,false); continue; }
		boot(target,true);
		struct trial t={.img=image};
		assert(healthy(&t)==UNCERTAIN);
		boot(f==4?stable:target,false);
		if (f==5) {
			struct image next=image;
			next.slot=stable;
			assert(stage(&io,candidate,&next) && installs==1 && writes==5);
			g.env_valid=3-g.env_valid;
			boot(stable,false);
		}
	}
	/* A reported failure after durable commit is distinct from a lost write. */
	for (int f=1;f<=5;f++) {
		init(); after_write=f;
		int rc=stage(&io,old,&image);
		assert((rc!=0)==(f==1));
		if (f==2 || f==3) {
			boot(stable,false);
			continue;
		}
		boot(target,true);
		if (f==1) { boot(stable,false); continue; }
		assert(healthy(&(struct trial){.img=image})==UNCERTAIN);
		boot(target,false);
	}
	init();
	assert(!stage(&io,old,&image));
	rewind(volume);
	assert(fputc(0,volume)!=EOF && !fflush(volume));
	boot(stable,false);
	init();
	assert(!stage(&io,old,&image));
	boot(target,true);
	struct record consumed[2]={disk[0],disk[1]};
	for (int k=1;k<=2;k++) {
		g.env_valid=k;
		boot(stable,false);
	}
	assert(!clear_failed(&io,old));
	boot(stable,false);
	memcpy(disk,consumed,sizeof(disk));
	struct trial t={.img=image};
	assert(observe(&io,&t,candidate,"stale",0,ALL_OK)==ROLLBACK);
	assert(observe(&io,&t,candidate,image.ticket,1,ALL_OK)==UNCERTAIN);
	bad=candidate;
	bad.persistent=false;
	assert(observe(&io,&(struct trial){.img=image},bad,image.ticket,1,ALL_OK)==ROLLBACK);
	assert(healthy(&(struct trial){.img=image})==CONFIRMED);
	boot(target,false);
	memcpy(disk,consumed,sizeof(disk));
	t=(struct trial){.img=image,.trial_only=true};
	assert(healthy(&t)==WAIT);
	assert(observe(&io,&t,candidate,image.ticket,180,ALL_OK)==ROLLBACK);
	boot(stable,false);
	for (unsigned bit=1;bit<=WIFI_PATH;bit<<=1) {
		t=(struct trial){.img=image};
		for (unsigned n=0;n<120;n+=5)
			assert(observe(&io,&t,candidate,image.ticket,n,
				       n==55?ALL_OK^bit:ALL_OK)==WAIT);
		assert(observe(&io,&t,candidate,image.ticket,180,ALL_OK)==ROLLBACK);
	}
	t=(struct trial){.img=image};
	assert(observe(&io,&t,candidate,image.ticket,1,ALL_OK)==WAIT);
	assert(observe(&io,&t,candidate,image.ticket,61,ALL_OK)==WAIT);
	assert(observe(&io,&t,candidate,image.ticket,60,ALL_OK)==ROLLBACK);
	t=(struct trial){.img=image};
	t.img.sha[0]^=1;
	assert(healthy(&t)==ROLLBACK);
	broken=4;
	assert(healthy(&(struct trial){.img=image})==ROLLBACK);
	broken=0;
	t=(struct trial){.img=image};
	assert(healthy(&t)==CONFIRMED);
	assert(observe(&io,&t,candidate,image.ticket,65,ALL_OK)==UNCERTAIN);
	boot(target,false);
	fclose(source);
	printf("PASS %c -> %c (%u bytes), write faults, resets, timeout, promotion\n",
	       stable,target,image.bytes);
}
int main(void)
{
	assert(volume_ok(4096,0,"fit_a") && !label_ok("fit_a",NULL,0));
	exercise('b',"B.fit.lab");
	exercise('a',"A.fit.lab");
	fclose(volume);
	assert(!remove("inactive.tmp"));
}
