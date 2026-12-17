// SPDX-License-Identifier: GPL-2.0-or-later
/* Trial-only by default. The promotion build can only commit environments. */
#if defined(XR_PROMOTE) && defined(XR_TRIAL_ONLY)
#error conflicting trial profiles
#endif
#define _GNU_SOURCE
#include "ab_health.h"
#include "ab_env.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int deny(const struct image *img) { (void)img; return -1; }
#ifdef XR_PROMOTE
static struct gate g;
static int overlay_check(char slot)
{
	char state[2];
	return slot!=g.trial.img.slot || media_running(slot,g.trial.img.ticket) ||
	       readlink("/overlay/.fs_state",state,sizeof(state))!=1 || state[0]!='2';
}
#else
static int overlay_check(char slot) { (void)slot; return -1; }
#endif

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
enum policy { POLICY_WITNESS, POLICY_AUTO, POLICY_TRIAL };

static const char *policy_name(enum policy p)
{
	return p==POLICY_AUTO ? "auto" : p==POLICY_TRIAL ? "trial" : "witness";
}

static const char *result_name(enum result r)
{
	switch (r) {
	case WAIT: return "wait";
	case CONFIRMED: return "confirmed";
	case ROLLBACK: return "rollback";
	default: return "uncertain";
	}
}

static bool read_root_file(const char *path,char *buf,size_t cap,bool strict_mode)
{
	int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
	if (fd<0) return false;
	struct stat st;
	bool ok=!fstat(fd,&st) && S_ISREG(st.st_mode) && !st.st_uid &&
		(!strict_mode || (st.st_mode&07777)==0600) &&
		st.st_size>0 && (size_t)st.st_size<cap;
	ssize_t n=ok ? read(fd,buf,(size_t)st.st_size) : -1;
	close(fd);
	if (!ok || n!=st.st_size) return false;
	buf[n]=0;
	return true;
}

#ifdef XR_PROMOTE
static enum policy read_policy(const char *ticket)
{
	char buf[64], want[48];
	if (!read_root_file("/overlay/.xr_trial_policy",buf,sizeof(buf),false))
		return POLICY_WITNESS;
	snprintf(want,sizeof(want),"auto:%s\n",ticket);
	if (!strcmp(buf,want)) return POLICY_AUTO;
	snprintf(want,sizeof(want),"trial:%s\n",ticket);
	if (!strcmp(buf,want)) return POLICY_TRIAL;
	return POLICY_WITNESS;
}
#endif

static bool ticket_signal(const char *path,const char *ticket)
{
	char buf[48], want[40];
	snprintf(want,sizeof(want),"%s\n",ticket);
	return read_root_file(path,buf,sizeof(buf),true) && !strcmp(buf,want);
}

static void write_state(const struct gate *st,enum policy pol,enum result rc,
			bool confirm_req)
{
	struct timespec ts={0};
	clock_gettime(CLOCK_BOOTTIME,&ts);
	uint64_t now=(uint64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;
	unsigned elapsed=(unsigned)(now/1000);
	unsigned healthy=st->since && now>=st->since ? (unsigned)((now-st->since)/1000) : 0;
	int fd=open("state.json.new",O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0644);
	if (fd<0) return;
	char buf[512];
	int n=snprintf(buf,sizeof(buf),
		"{\"slot\":\"%c\",\"ticket\":\"%s\",\"policy\":\"%s\","
		"\"result\":\"%s\",\"elapsed_s\":%u,\"budget_s\":180,"
		"\"healthy_s\":%u,\"target_s\":60,\"wdt_left\":%u,"
		"\"wdt_fed\":%s,\"health_mask\":%u,\"confirm_pending\":%s}\n",
		st->trial.img.slot,st->trial.img.ticket,policy_name(pol),
		result_name(rc),elapsed,healthy,st->left,
		(st->fed && now>=st->fed && now-st->fed<=8000)?"true":"false",
		st->last_mask,confirm_req?"true":"false");
	if (n>0 && (size_t)n<sizeof(buf)) {
		bool ok=write(fd,buf,(size_t)n)==n && !fchmod(fd,0644);
		if (close(fd) || !ok || rename("state.json.new","state.json"))
			unlink("state.json.new");
	} else {
		close(fd);
		unlink("state.json.new");
	}
}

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
			  .authorize=deny,.overlay_ok=overlay_check};
#ifndef XR_PROMOTE
	struct gate g={.trial={.trial_only=true}};
#endif
	struct image *img=&g.trial.img;
	if (ab_begin(&s) || !identify(img,dt[0]) || media_fit_size(img)) return 1;
	enum policy pol=POLICY_TRIAL;
#ifdef XR_PROMOTE
	pol=read_policy(img->ticket);
	if (pol==POLICY_TRIAL) g.trial.trial_only=true;
	else if (pol==POLICY_AUTO) g.local_mode=true;
#endif
	bool mailbox=(!mkdir("/tmp/xr-trial",0755) || !chmod("/tmp/xr-trial",0755)) &&
		     !chdir("/tmp/xr-trial");
	enum result rc=WAIT;
	do {
		bool want_confirm=false;
		if (mailbox && ticket_signal("rollback",img->ticket)) {
			unlink("rollback");
			rc=ab_observe(&g.trial,img->ticket,180,0);
			break;
		}
#ifdef XR_PROMOTE
		if (mailbox && ticket_signal("confirm",img->ticket))
			want_confirm=true;
#endif
		if (pol==POLICY_AUTO || want_confirm) {
			sleep(1);
			rc=health_sample_local(&g,want_confirm);
		} else {
			struct challenge req;
			unsigned char sig[64];
			bool got=false;
			if (mailbox && !health_request(&g,&req))
				got=exchange_receipt(&req,sig);
			else sleep(1);
			rc=health_sample(&g,got?sig:NULL);
			if (rc==WAIT && !got) usleep(100000);
		}
		if (mailbox) write_state(&g,pol,rc,want_confirm);
	} while (rc==WAIT);
	if (mailbox) {
		unlink("challenge");
		unlink("reply");
		unlink("confirm");
		write_state(&g,pol,rc,false);
	}
#ifdef XR_PROMOTE
	if (rc==CONFIRMED) {
		unlink("/overlay/.xr_trial_policy");
		fprintf(stderr,"XR health verified, slot %c confirmed in both copies\n",img->slot);
		ab_end();
		return 0;
	}
#endif
	if (rc!=ROLLBACK || !ab_consumed(img)) {
		fprintf(stderr,"XR trial uncertain, no automatic reboot\n");
		return 1;
	}
	fprintf(stderr,"XR trial rollback, requesting normal reboot\n");
	execl("/sbin/reboot","reboot",(char *)NULL);
	return 1;
}
#endif
