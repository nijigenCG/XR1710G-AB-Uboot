// SPDX-License-Identifier: GPL-2.0-or-later
#include "ab_store.h"
#include "ab_env.h"
#include <openssl/evp.h>
#include <stdlib.h>
#include <string.h>

static struct session active;
static struct raw_env cache[2];
static int selected=-1;
static bool locked, armed, finished;
static struct image approved;
static const char *boot_ticket;

static int read_raw(struct raw_env raw[2])
{
	return media_read(PRIMARY,raw,ENV_BYTES) ||
	       media_read(SECONDARY,raw+1,ENV_BYTES);
}

static int read_pair(struct record pair[2])
{
	selected=-1;
	if (!locked || read_raw(cache)) return -1;
	selected=env_pair(cache,pair);
	return selected<0 ? -1:0;
}

static int commit(const struct record *next)
{
	struct raw_env snapshot[2], out, check;
	int src=selected;
	selected=-1;
	if (!locked || src<0 || media_running(active.mounts.running,boot_ticket) ||
	    read_raw(snapshot) || memcmp(snapshot,cache,sizeof(cache)) ||
	    env_next(cache+src,next,&out)) return -1;
	enum volume dest=src ? PRIMARY:SECONDARY;
	return media_write(dest,&out,sizeof(out)) ||
	       media_read(dest,&check,sizeof(check)) || memcmp(&out,&check,sizeof(out));
}

static bool matches(const unsigned char *buf, const struct image *img)
{
	unsigned char digest[32];
	unsigned len;
	return EVP_Digest(buf,img->bytes,digest,&len,EVP_sha256(),NULL)==1 &&
	       len==32 && !memcmp(digest,img->sha,32);
}

static int preflight(const struct image *img)
{
	armed=false;
	if (!locked || !active.source || active.length!=img->bytes ||
	    img->bytes<4096 || img->bytes>64u*1024*1024 ||
	    img->slot!=(active.mounts.running=='a'?'b':'a') ||
	    !active.permit || active.authorize(img) ||
	    media_authorize(active.permit,img,active.source,active.length)) return -1;
	approved=*img;
	armed=true;
	return 0;
}

static enum volume target(char slot)
{
	return slot=='a'?FIT_A:FIT_B;
}

static int install(const struct image *img)
{
	if (!armed) return -1;
	armed=false;
	struct raw_env snapshot[2];
	if (!locked || media_running(active.mounts.running,NULL) || selected<0 || img->slot!=approved.slot ||
	    img->bytes!=approved.bytes || memcmp(img->sha,approved.sha,32) ||
	    memcmp(img->ticket,approved.ticket,33) || read_raw(snapshot) ||
	    memcmp(snapshot,cache,sizeof(cache)) || !matches(active.source,img))
		return -1;
	return media_write(target(img->slot),active.source,img->bytes);
}

static int verify(const struct image *img)
{
	if (!locked || (img->slot!='a' && img->slot!='b') ||
	    img->bytes<4096 || img->bytes>64u*1024*1024) return -1;
	unsigned char *data=malloc(img->bytes);
	if (!data) return -1;
	int rc=media_read(target(img->slot),data,img->bytes) ||
	       !matches(data,img) || active.overlay_ok(img->slot);
	free(data);
	return rc;
}

static const struct storage io={read_pair,commit,preflight,install,verify};

int ab_begin(const struct session *s)
{
	if (locked || !s || !s->authorize || !s->overlay_ok ||
	    (s->mounts.running!='a' && s->mounts.running!='b') ||
	    s->mounts.root!=s->mounts.running || s->mounts.overlay!=s->mounts.running ||
	    !s->mounts.persistent || media_lock()) return -1;
	active=*s;
	locked=true;
	return 0;
}

int ab_stage(const struct image *img)
{
	if (!locked || finished || !img) return -1;
	finished=true;
	if (media_running(active.mounts.running,NULL)) return -1;
	return stage(&io,active.mounts,img);
}

int ab_clear(void)
{
	if (!locked || finished) return -1;
	finished=true;
	if (media_running(active.mounts.running,NULL)) return -1;
	return clear_failed(&io,active.mounts);
}

enum result ab_observe(struct trial *trial, const char *ticket, uint32_t now,
		       unsigned health)
{
	if (!locked || finished || !trial) return UNCERTAIN;
	if (!ticket || media_running(active.mounts.running,ticket)) {
		finished=true;
		return ROLLBACK;
	}
	boot_ticket=ticket;
	enum result rc=observe(&io,trial,active.mounts,ticket,now,health);
	boot_ticket=NULL;
	if (rc!=WAIT) finished=true;
	return rc;
}

/* ROLLBACK alone is not permission to reset. Revalidate both durable
 * copies and live mounts under the same transaction lock. */
bool ab_consumed(const struct image *img)
{
	struct record pair[2];
	if (!locked || !finished || !img || img->slot!=active.mounts.running ||
	    img->ticket[32] || media_running(img->slot,img->ticket) || read_pair(pair))
		return false;
	for (int i=0;i<2;i++)
		if (pair[i].stable!=(img->slot=='a'?'b':'a') ||
		    pair[i].pending!=img->slot || pair[i].tries!='0' ||
		    memcmp(pair[i].ticket,img->ticket,33) || memcmp(pair[i].sha,img->sha,32))
			return false;
	return true;
}

void ab_end(void)
{
	if (locked) media_unlock();
	locked=armed=finished=false;
	selected=-1;
	active=(struct session){0};
}
