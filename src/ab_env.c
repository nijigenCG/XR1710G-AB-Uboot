// SPDX-License-Identifier: GPL-2.0-or-later
#include "ab_env.h"
#include <string.h>
#include <stdio.h>
#include <zlib.h>

static const char alphabet[] = "0123456789abcdef";

static void checksum(const struct raw_env *e, uint8_t out[4])
{
	uint32_t n = crc32(0, (const unsigned char *)e->data, sizeof(e->data));
	for (int i=0; i<4; i++)
		out[i] = n >> (8*i);
}

static int clean(const struct record *r)
{
	return !r->pending && !r->tries && !memcmp(r->ticket,(char[33]){0},33) &&
	       !memcmp(r->sha,(uint8_t[32]){0},32);
}

static int valid_record(const struct record *r)
{
	if (r->stable != 'a' && r->stable != 'b')
		return 0;
	return clean(r) || (r->pending == (r->stable=='a' ? 'b':'a') &&
		(r->tries=='0' || r->tries=='1') && !r->ticket[32] &&
		strspn(r->ticket,alphabet)==32 && memcmp(r->sha,(uint8_t[32]){0},32));
}

/* Parse only canonical ab1 records. No defaults or CRC recovery here.
 * Retain non-transaction fields exactly as exported by U-Boot. */
static int parse(const struct raw_env *e, struct record *r, char *keep)
{
	const char *p=e->data, *end=p+sizeof(e->data);
	uint8_t crc[4];
	enum fields {
		STABLE=1, PENDING=2, TRIES=4, TICKET=8, SHA=16, LAYOUT=32, BOOT=64,
		BASE=STABLE|LAYOUT|BOOT, TRIAL=BASE|PENDING|TRIES|TICKET|SHA
	};
	unsigned seen=0;
	int used=0;

	checksum(e,crc);
	if (memcmp(crc,e->crc,4))
		return -1;
	*r=(struct record){0};
	while (p<end && *p) {
		const char *nul=memchr(p,0,end-p);
		const char *eq=nul ? memchr(p,'=',nul-p) : NULL;
		if (!eq || eq==p || *p=='#') return -1;
		for (const char *q=p; q<eq; ++q)
			if ((unsigned char)*q<=32) return -1;
		size_t k=eq-p;
		for (const char *q=e->data; q<p; q+=strlen(q)+1)
			if (!strncmp(q,p,k+1)) return -1;
		const char *v=eq+1;
		size_t n=nul-v;
		if (!strncmp(p,"xr_confirmed=",13) && n==1) {
			r->stable=*v;
			seen|=STABLE;
		} else if (!strncmp(p,"xr_pending=",11) && n==1) {
			r->pending=*v;
			seen|=PENDING;
		} else if (!strncmp(p,"xr_tries=",9) && n==1) {
			r->tries=*v;
			seen|=TRIES;
		} else if (!strncmp(p,"xr_ticket=",10) && n==32) {
			memcpy(r->ticket,v,32);
			seen|=TICKET;
		} else if (!strncmp(p,"xr_sha256=",10) && n==64 && strspn(v,alphabet)==64) {
			for (int i=0;i<32;i++)
				r->sha[i]=16*(strchr(alphabet,v[2*i])-alphabet)+
					(strchr(alphabet,v[2*i+1])-alphabet);
			seen|=SHA;
		} else {
			if (!strcmp(p,"xr_layout=ab1")) seen|=LAYOUT;
			else if (!strncmp(p,"xr_",3)) return -1;
			if (!strcmp(p,"bootcmd=xrboot")) seen|=BOOT;
			size_t len=nul-p+1;
			if (keep) memcpy(keep+used,p,len);
			used+=len;
		}
		p=nul+1;
	}
	if (p==end || (seen!=BASE && seen!=TRIAL) || !valid_record(r)) return -1;
	return used;
}

/* The flag is outside the CRC. Only adjacent sequences are admissible. */
int env_pair(const struct raw_env raw[2], struct record pair[2])
{
	uint8_t delta=raw[0].serial-raw[1].serial;
	int newest=delta==1 ? 0:1;
	if ((delta!=1 && delta!=255) || parse(raw+newest,pair,NULL)<0 ||
	    parse(raw+1-newest,pair+1,NULL)<0) return -1;
	return newest;
}

int env_next(const struct raw_env *current, const struct record *next,
	     struct raw_env *out)
{
	struct record prior;
	char sha[65];
	if (out==current || !valid_record(next)) return -1;
	memset(out,0,sizeof(*out));
	int off=parse(current,&prior,out->data);
	if (off<0) return -1;
	out->serial=current->serial+1;
	size_t left=sizeof(out->data)-off;
	int len=snprintf(out->data+off,left,"xr_confirmed=%c",next->stable);
	if (len<0 || (size_t)len+2>left) return -1;
	if (!clean(next)) {
		off+=len+1;
		left-=len+1;
		for (int i=0;i<32;i++) {
			sha[2*i]=alphabet[next->sha[i]>>4];
			sha[2*i+1]=alphabet[next->sha[i]&15];
		}
		sha[64]=0;
		len=snprintf(out->data+off,left,
			     "xr_pending=%c%cxr_tries=%c%cxr_ticket=%s%cxr_sha256=%s",
			     next->pending,0,next->tries,0,next->ticket,0,sha);
		if (len<0 || (size_t)len+2>left) return -1;
	}
	checksum(out,out->crc);
	return 0;
}
