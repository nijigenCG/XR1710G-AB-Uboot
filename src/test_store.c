// SPDX-License-Identifier: GPL-2.0-or-later
/* This test replaces only the transport. No Linux device is opened. */
#define _GNU_SOURCE
#include "ab_health.c"
#define XR_TEST_RUNNER
#include "ab_trial.c"
#include "ab_env.h"
#include <assert.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static struct raw_env env[2];
static unsigned char *candidate;
static size_t capacity;
static int writes, fault, held;
static enum volume allowed;
static const char base[]="bootcmd=xrboot\0keep=a=b\\c\0xr_layout=ab1\0xr_confirmed=a\0";

static void seal(struct raw_env *e)
{
	uint32_t crc=crc32(0,(const unsigned char *)e->data,sizeof(e->data));
	for (int i=0;i<4;i++) e->crc[i]=crc>>(8*i);
}

static void reset(char stable)
{
	assert(!held);
	memset(env,0,sizeof(env));
	memcpy(env[0].data,base,sizeof(base));
	env[0].data[sizeof(base)-3]=stable;
	env[0].serial=255;
	seal(&env[0]);
	env[1]=env[0];
	env[1].serial=254;
	writes=fault=0;
}

int media_running(char slot,const char *ticket)
{
	(void)slot; (void)ticket;
	return fault==7;
}
int media_authorize(const struct permit *permit,const struct image *img,
		    const unsigned char *src,size_t length)
{
	(void)permit; (void)img; (void)src; (void)length;
	return fault==8;
}
int media_lock(void) { assert(!held); held=1; return 0; }
void media_unlock(void) { assert(held); held=0; }
int media_read(enum volume id, void *buf, size_t n)
{
	assert(held);
	if (id==allowed) {
		assert(n==capacity);
		memcpy(buf,candidate,n);
		if (fault==3) ((unsigned char *)buf)[n-1]^=1;
	} else {
		assert(id<=SECONDARY && n==ENV_BYTES);
		memcpy(buf,&env[id],n);
	}
	return 0;
}
int media_write(enum volume id, const void *buf, size_t n)
{
	assert(held);
	++writes;
	if (id==allowed) {
		assert(n==capacity);
		memcpy(candidate,buf,n);
		if (fault==2) return -1;
	} else {
		assert(id<=SECONDARY && n==ENV_BYTES);
		memcpy(&env[id],buf,n);
		if (fault==5) env[id].crc[1]^=1;
	}
	return 0;
}
static int authorize(const struct image *img)
{
	assert(img->bytes==capacity);
	if (fault==6) env[1].serial^=1;
	return fault==1;
}
static int overlay_ok(char slot)
{
	assert(slot==(allowed==FIT_A?'a':'b'));
	return fault==4;
}

static void codec(void)
{
	struct record pair[2];
	struct raw_env out;
	reset('a');
	for (unsigned i=0;i<256;i++) {
		env[0].serial=i;
		env[1].serial=i+1;
		assert(env_pair(env,pair)==1);
		env[0].serial=i+2;
		assert(env_pair(env,pair)==0);
	}
	env[1].serial=env[0].serial;
	assert(env_pair(env,pair)<0);
	env[1].serial+=2;
	assert(env_pair(env,pair)<0);
	reset('a');
	env[0].crc[0]^=1;
	assert(env_pair(env,pair)<0);
	reset('a');
	strcpy(env[0].data+sizeof(base)-1,"xr_confirmed=b");
	seal(env);
	assert(env_pair(env,pair)<0);
	reset('a');
	strcpy(env[0].data+sizeof(base)-1,"xr_tries=1");
	seal(env);
	assert(env_pair(env,pair)<0);
	reset('a');
	env[0].data[8]='!';
	seal(env);
	assert(env_pair(env,pair)<0);
	reset('a');
	memset(env[0].data,'x',sizeof(env[0].data));
	seal(env);
	assert(env_pair(env,pair)<0);
	reset('a');
	char *p=env[0].data+sizeof(base)-1;
	strcpy(p,"large=");
	memset(p+6,'x',sizeof(env[0].data)-sizeof(base)-10);
	seal(env);
	assert(env_pair(env,pair)==0);
	struct record pending={.stable='a',.pending='b',.tries='1',
		.ticket="0123456789abcdef0123456789abcdef",.sha={1}};
	assert(env_next(env,&pending,&out)<0);
	puts("PASS ab1 codec, sequence wrap, CRC, duplicates, truncation and capacity");
}

static void exercise(char stable, const char *file)
{
	char slot=stable=='a'?'b':'a';
	allowed=slot=='a'?FIT_A:FIT_B;
	FILE *f=fopen(file,"rb");
	assert(f && !fseek(f,0,SEEK_END));
	long size=ftell(f);
	assert(size>=4096 && size<=67108864);
	capacity=size;
	unsigned char *src=malloc(capacity);
	candidate=malloc(capacity);
	rewind(f);
	assert(src && candidate && fread(src,1,capacity,f)==capacity);
	fclose(f);
	struct image img={.slot=slot,.bytes=capacity,
		.ticket="abcdef0123456789abcdef0123456789"};
	assert(EVP_Digest(src,capacity,img.sha,NULL,EVP_sha256(),NULL)==1);
	struct session s={{stable,stable,stable,true},src,capacity,authorize,overlay_ok,&(struct permit){{0}}};
	struct record pair[2];
	reset(stable);
	assert(ab_stage(&img));
	s.mounts.overlay=slot;
	assert(ab_begin(&s));
	s.mounts.overlay=stable;
	assert(!ab_begin(&s) && ab_begin(&s));
	img.slot=stable;
	assert(ab_stage(&img) && !writes);
	ab_end();
	assert(!ab_begin(&s));
	img.slot=slot;
	img.sha[2]^=1;
	assert(ab_stage(&img) && !writes);
	img.sha[2]^=1;
	ab_end();
	for (int i=1;i<=8;++i) {
		reset(stable);
		fault=i;
		assert(!ab_begin(&s));
		assert(ab_stage(&img));
		fault=0;
		assert(ab_stage(&img));
		assert(writes==((i==1 || i>=6)?0:(i==5?2:1)));
		ab_end();
	}
	reset(stable);
	assert(!ab_begin(&s));
	assert(!ab_stage(&img) && writes==2);
	assert(ab_stage(&img) && writes==2);
	ab_end();
	assert(env_pair(env,pair)==1 && env[1].serial==0);
	assert(pair[0].pending==slot && pair[0].tries=='1' && !pair[1].pending);
	assert(!memcmp(pair[0].sha,img.sha,32) && !strcmp(pair[0].ticket,img.ticket));
	assert(!memcmp(env[1].data,base,sizeof("bootcmd=xrboot\0keep=a=b\\c")));
	/* Emulate both durable saves by xrboot before kernel handoff. */
	pair[0].tries='0';
	assert(!env_next(&env[1],pair,&env[0]));
	assert(!env_next(&env[0],pair,&env[1]));
	struct raw_env consumed[2]={env[0],env[1]};
	assert(!ab_begin(&s));
	assert(!ab_clear());
	ab_end();
	assert(env_pair(env,pair)==1 && !pair[0].pending && !pair[1].pending);
	assert(pair[0].stable==stable && pair[1].stable==stable);
	memcpy(env,consumed,sizeof(env));
	s.mounts=(struct mounts){slot,slot,slot,true};
	s.source=NULL;
	assert(!ab_begin(&s));
	assert(ab_clear());
	ab_end();
	assert(!ab_begin(&s));
	struct image bound;
	assert(!identify(&bound,stable) && !identify(&bound,'r'));
	assert(identify(&bound,slot) && !strcmp(bound.ticket,img.ticket) &&
	       !memcmp(bound.sha,img.sha,32) && deny(&bound) && no_overlay_write(slot));
	env[0].crc[0]^=1;
	assert(!identify(&bound,slot));
	env[0].crc[0]^=1;
	fault=7;
	assert(!identify(&bound,slot));
	fault=0;
	EVP_PKEY_CTX *ctx=EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519,NULL);
	EVP_PKEY *key=NULL;
	assert(ctx && EVP_PKEY_keygen_init(ctx)==1 && EVP_PKEY_keygen(ctx,&key)==1);
	EVP_PKEY_CTX_free(ctx);
	struct challenge c;
	unsigned char sig[64];
	unsigned local=SPACE|BRIDGE|NPU_OK;
	int before=writes;
	for (int mode=0;mode<=11;mode++) {
		struct gate g={.trial={.img=img,.trial_only=mode==6}};
		enum result rc=WAIT;
		for (unsigned i=1;i<180 && rc==WAIT;i++) {
			uint64_t ms=i*1000+123;
			assert(!issue(&g,&c,ms) && issue(&g,&c,ms));
			if (mode==0) c.ticket[0]^=1;
			if (mode==1) c.slot^=1;
			if (mode==2) c.digest[0]^=1;
			if (mode!=3 || i==1) {
				EVP_MD_CTX *md=EVP_MD_CTX_new();
				size_t n=sizeof(sig);
				assert(md && EVP_DigestSignInit(md,NULL,NULL,NULL,key)==1 &&
				       EVP_DigestSign(md,sig,&n,(void *)&c,sizeof(c))==1 && n==64);
				EVP_MD_CTX_free(md);
			}
			if (mode==4) g.issued=ms>2000 ? ms-2001 : 0;
			rc=sample(&g,ms,mode==5?24:24-i%5,
				  mode==7 || mode==9 || mode==10 || (mode==11 && i==63)?BRIDGE:local,
				  key,mode==8?NULL:sig);
			if (mode==11) assert(rc==(i<124?WAIT:CONFIRMED));
		}
		if (mode==11) {
			assert(rc==CONFIRMED);
			break;
		}
		assert(rc==WAIT && writes==before);
		if (mode==9) env[0].crc[0]^=1;
		if (mode==10) fault=7;
		assert(sample(&g,180000,24,local,key,NULL)==
		       (mode>=9?UNCERTAIN:ROLLBACK));
		assert(writes==before && sample(&g,181000,24,local,key,NULL)==UNCERTAIN);
		memcpy(env,consumed,sizeof(env));
		fault=0;
		ab_end();
		assert(!ab_begin(&s));
	}
	EVP_PKEY_free(key);
	puts("PASS health: ticket, slot, digest, replay, expiry, stalled WDT, trial only, local fault, absent peer, CRC, mounts, recovery");
	ab_end();
	assert(env_pair(env,pair)==1 && pair[0].stable==slot && pair[1].stable==slot);
	assert(!pair[0].pending && !pair[1].pending);
	assert(!memcmp(env[0].data,base,sizeof("bootcmd=xrboot\0keep=a=b\\c")));
	free(src);
	free(candidate);
	printf("PASS store %c -> %c, failures, rollback cleanup and mirrored promotion\n",stable,slot);
}
int main(void)
{
	codec();
	exercise('a',"B.fit.lab");
	exercise('b',"A.fit.lab");
}
