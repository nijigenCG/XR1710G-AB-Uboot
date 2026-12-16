// SPDX-License-Identifier: GPL-2.0-or-later
/* Lab trial runner. Never stages, promotes, clears or writes an environment. */
#define _GNU_SOURCE
#include "ab_health.h"
#include "ab_env.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int deny(const struct image *img) { (void)img; return -1; }
static int no_overlay_write(char slot) { (void)slot; return -1; }

static bool identify(struct image *img,char slot)
{
	struct raw_env raw[2];
	struct record r[2];
	if ((slot!='a' && slot!='b') || media_read(PRIMARY,raw,ENV_BYTES) ||
	    media_read(SECONDARY,raw+1,ENV_BYTES) || env_pair(raw,r)<0)
		return false;
	for (unsigned i=0;i<2;i++)
		if (r[i].pending!=slot || r[i].tries!='0' ||
		    r[i].stable!=(slot=='a'?'b':'a') ||
		    memcmp(r[i].sha,r[0].sha,32) || memcmp(r[i].ticket,r[0].ticket,33))
			return false;
	if (media_running(slot,r->ticket)) return false;
	*img=(struct image){.slot=slot};
	memcpy(img->ticket,r->ticket,33);
	memcpy(img->sha,r->sha,32);
	return true;
}

#ifndef XR_TEST_RUNNER
/* A verifier using existing SSH must atomically rename the complete signature
 * to reply. Never evaluate peer commands or wait on a network socket. */
static bool exchange_receipt(const struct challenge *req,unsigned char sig[64])
{
	int fd=open("next",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
	if (fd<0) return false;
	bool ok=write(fd,req,sizeof(*req))==sizeof(*req);
	if (close(fd) || !ok || rename("next","challenge")) {
		unlink("next");
		return false;
	}
	sleep(1);
	fd=open("reply",O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
	if (fd<0) return false;
	unlink("reply");
	struct stat st;
	ok=!fstat(fd,&st) && S_ISREG(st.st_mode) && !st.st_uid &&
	   st.st_size==64 && read(fd,sig,64)==64;
	close(fd);
	return ok;
}

int main(void)
{
	char dt[3];
	int fd=open("/proc/device-tree/chosen/xr-slot",O_RDONLY|O_CLOEXEC);
	if (fd<0 || read(fd,dt,sizeof(dt))!=2 || dt[1]) return 1;
	close(fd);
	struct session s={.mounts={dt[0],dt[0],dt[0],true},
			  .authorize=deny,.overlay_ok=no_overlay_write};
	struct gate g={.trial={.trial_only=true}};
	struct image *img=&g.trial.img;
	if (ab_begin(&s) || !identify(img,dt[0]) || media_fit_size(img)) return 1;
	bool mailbox=!mkdir("/tmp/xr-trial",0700) && !chdir("/tmp/xr-trial");
	enum result rc;
	do {
		struct challenge req;
		unsigned char sig[64];
		bool got=false;
		if (mailbox && !health_request(&g,&req))
			got=exchange_receipt(&req,sig);
		else sleep(1);
		rc=health_sample(&g,got?sig:NULL);
		if (rc==WAIT && !got) usleep(100000);
	} while (rc==WAIT);
	if (mailbox) {
		unlink("challenge");
		unlink("reply");
	}
	if (rc!=ROLLBACK || !ab_consumed(img)) {
		fprintf(stderr,"XR trial uncertain, no automatic reboot\n");
		return 1;
	}
	fprintf(stderr,"XR lab trial expired, requesting normal reboot\n");
	execl("/sbin/reboot","reboot",(char *)NULL);
	return 1;
}
#endif
