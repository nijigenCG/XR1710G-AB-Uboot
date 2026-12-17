// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "ab_health.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <net/if.h>
#include <netinet/in.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#define WDT "/sys/class/watchdog/watchdog0/"
#define NET "/sys/class/net/"
#define AUTO_LOCAL_OK (SPACE|BRIDGE|NPU_OK|MANAGEMENT|SSH_OK|LUCI)
_Static_assert(sizeof(struct challenge)==109,"wire format");

static uint64_t milliseconds(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_BOOTTIME,&ts)) return 0;
	return (uint64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;
}

static int line(const char *path,const char *expected)
{
	char buf[96];
	FILE *f=fopen(path,"r");
	if (!f) return 0;
	int ok=fgets(buf,sizeof(buf),f) && !strcmp(buf,expected);
	fclose(f);
	return ok;
}

/* procd inherits /watchdog from preinit. Compare device numbers, not paths.
 * Never open the device or compete with PID 1 for keepalives. */
static unsigned watchdog_left_mode(bool require_trial_arm)
{
	if (!line(WDT "identity","Airoha Watchdog\n") ||
	    !line(WDT "state","active\n") || !line(WDT "timeout","24\n")) return 0;
	if (require_trial_arm &&
	    (!line("/sys/module/airoha_wdt/parameters/trial_arm","Y\n") ||
	     !line("/sys/module/watchdog/parameters/open_timeout","90\n"))) return 0;
	DIR *d=opendir("/proc/1/fd");
	if (!d) return 0;
	struct dirent *e;
	struct stat st;
	bool owned=false;
	while ((e=readdir(d))) {
		if (!fstatat(dirfd(d),e->d_name,&st,0) && S_ISCHR(st.st_mode) &&
		    st.st_rdev==makedev(10,130)) { owned=true; break; }
	}
	closedir(d);
	if (!owned) return 0;
	FILE *f=fopen(WDT "timeleft","r");
	if (!f) return 0;
	unsigned left;
	int ok=fscanf(f,"%u",&left)==1;
	fclose(f);
	return ok ? left : 0;
}

static unsigned watchdog_left(void)
{
	return watchdog_left_mode(true);
}

static bool tcp_listening(const char *path, unsigned want_port)
{
	FILE *f=fopen(path,"r");
	if (!f) return false;
	char buf[512];
	bool found=false;
	if (fgets(buf,sizeof(buf),f)) {
		while (fgets(buf,sizeof(buf),f)) {
			unsigned port=0, state=0;
			char *colon=strchr(buf,':');
			if (!colon) continue;
			colon=strchr(colon+1,':');
			if (!colon) continue;
			if (sscanf(colon+1,"%X %*s %X",&port,&state)==2 &&
			    port==want_port && state==0x0A) {
				found=true;
				break;
			}
		}
	}
	fclose(f);
	return found;
}

static bool luci_http_ok(void)
{
	int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
	if (fd<0) return false;
	struct timeval tv={.tv_sec=0,.tv_usec=800000};
	setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
	setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
	struct sockaddr_in sa={.sin_family=AF_INET,.sin_port=htons(80)};
	sa.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
	bool ok=false;
	if (!connect(fd,(struct sockaddr *)&sa,sizeof(sa))) {
		static const char req[]="GET /cgi-bin/luci/ HTTP/1.0\r\nHost: localhost\r\n\r\n";
		if (send(fd,req,sizeof(req)-1,MSG_NOSIGNAL)==(ssize_t)(sizeof(req)-1)) {
			char resp[2048];
			size_t total=0;
			while (total+1<sizeof(resp)) {
				ssize_t n=recv(fd,resp+total,sizeof(resp)-1-total,0);
				if (n<=0) break;
				total+=(size_t)n;
			}
			resp[total]=0;
			if ((!strncmp(resp,"HTTP/1.0 200",12) || !strncmp(resp,"HTTP/1.1 200",12) ||
			     !strncmp(resp,"HTTP/1.0 403",12) || !strncmp(resp,"HTTP/1.1 403",12)) &&
			    (strstr(resp,"luci") || strstr(resp,"sysauth")))
				ok=true;
		}
	}
	close(fd);
	return ok;
}

static bool br_lan_ipv4_ok(void)
{
	int fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);
	if (fd<0) return false;
	struct ifreq ifr={0};
	snprintf(ifr.ifr_name,sizeof(ifr.ifr_name),"br-lan");
	bool ok=!ioctl(fd,SIOCGIFADDR,&ifr) &&
		((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr.s_addr!=0;
	close(fd);
	return ok;
}

static unsigned local_services_ok(void)
{
	static const char *const wired[]={"wan","lan2","lan3","lan4"};
	unsigned mask=0;
	bool link_up=false;
	for (unsigned i=0;i<4;i++) {
		char st[96], cr[96];
		snprintf(st,sizeof(st),NET "br-lan/brif/%s/state",wired[i]);
		snprintf(cr,sizeof(cr),NET "%s/carrier",wired[i]);
		if (line(st,"3\n") && line(cr,"1\n")) {
			link_up=true;
			break;
		}
	}
	if (link_up && br_lan_ipv4_ok()) mask|=MANAGEMENT;
	if (tcp_listening("/proc/net/tcp",22) || tcp_listening("/proc/net/tcp6",22))
		mask|=SSH_OK;
	if ((tcp_listening("/proc/net/tcp",80) || tcp_listening("/proc/net/tcp6",80)) &&
	    luci_http_ok())
		mask|=LUCI;
	return mask;
}

static unsigned local_status(struct gate *g)
{
	struct statvfs v;
	unsigned mask=0;
	if (!statvfs("/overlay",&v) && !(v.f_flag&ST_RDONLY) && v.f_frsize &&
	    v.f_bavail>=(8388607ULL/v.f_frsize)+1) mask|=SPACE;
	if (line(NET "br-lan/operstate","up\n") &&
	    line(NET "br-lan/brif/phy0.0-ap0/state","3\n") &&
	    line(NET "br-lan/brif/phy0.1-ap0/state","3\n") &&
	    line(NET "br-lan/brif/phy0.2-ap0/state","3\n")) mask|=BRIDGE;
	FILE *f=fopen("/sys/kernel/debug/airoha_npu/info","r");
	unsigned errors,timeouts;
	char buf[160];
	bool cores[8]={0};
	if (!f) return mask;
	int ok=fgets(buf,sizeof(buf),f) && !strncmp(buf,"firmware: ",10) &&
	       fscanf(f,"mailbox_errors: %u\nmailbox_timeouts: %u",&errors,&timeouts)==2;
	while (fgets(buf,sizeof(buf),f)) {
		unsigned i,pc,sp,lr;
		if (sscanf(buf,"core%u: pc=%x sp=%x lr=%x",&i,&pc,&sp,&lr)==4 &&
		    i<8 && pc && sp && lr) cores[i]=true;
	}
	ok=ok && !ferror(f);
	fclose(f);
	for (unsigned i=0;i<8;i++) ok=ok && cores[i];
	if (ok && !timeouts) {
		if (g->baseline && g->errors==errors) mask|=NPU_OK;
		g->errors=errors;
		g->baseline=true;
	} else g->baseline=false;
	return mask;
}

static int issue(struct gate *g,struct challenge *out,uint64_t now)
{
	const struct image *img=&g->trial.img;
	if (!now || now>=180000 || g->trial.finished || g->pending) return -1;
	struct challenge c={.tag="XR-ALL-OK-v1",.slot=img->slot};
	memcpy(c.ticket,img->ticket,32);
	memcpy(c.digest,img->sha,32);
	if (RAND_bytes(c.nonce,sizeof(c.nonce))!=1) return -1;
	g->issued=now;
	g->pending=true;
	*out=g->challenge=c;
	return 0;
}

int health_request(struct gate *g,struct challenge *out)
{
	return issue(g,out,milliseconds());
}

static bool signed_ok(struct gate *g,EVP_PKEY *key,const unsigned char *sig)
{
	if (!key || !sig || EVP_PKEY_base_id(key)!=EVP_PKEY_ED25519) return false;
	EVP_MD_CTX *ctx=EVP_MD_CTX_new();
	bool ok=ctx && EVP_DigestVerifyInit(ctx,NULL,NULL,NULL,key)==1 &&
		EVP_DigestVerify(ctx,sig,64,(void *)&g->challenge,sizeof(g->challenge))==1;
	EVP_MD_CTX_free(ctx);
	return ok;
}

/* Call at 1-2s cadence even on network failure (NULL signature). */
static enum result sample(struct gate *g,uint64_t now,unsigned left,unsigned local,
			  EVP_PKEY *key,const unsigned char *sig)
{
	struct trial *t=&g->trial;
	bool fresh=g->pending && now>=g->issued && now-g->issued<=2000 &&
		g->challenge.slot==t->img.slot && !memcmp(g->challenge.ticket,t->img.ticket,32) &&
		!memcmp(g->challenge.digest,t->img.sha,32);
	g->pending=false;
	if (!now || now<g->sampled || t->finished) {
		t->finished=true;
		return UNCERTAIN;
	}
	if (now-g->sampled>3000 || left<12 || left>24) {
		g->fed=0;
		g->left=0;
	}
	if (g->left && left>g->left && now>g->sampled) g->fed=now;
	g->left=left>=12 && left<=24 ? left:0;
	g->last_mask=local;
	g->sampled=now;
	bool ok;
	if (g->local_mode)
		ok=g->fed && now-g->fed<=8000 && (local&AUTO_LOCAL_OK)==AUTO_LOCAL_OK;
	else
		ok=g->fed && now-g->fed<=8000 && local==(SPACE|BRIDGE|NPU_OK) &&
		   fresh && signed_ok(g,key,sig);
	if (!ok) g->since=0;
	else if (!g->since) g->since=now;
	/* observe() measures whole seconds. Never round a short window up. */
	if (ok && now-g->since<60000 && t->tracking && now/1000-t->first>=60)
		t->first++;
	enum result rc=ab_observe(t,t->img.ticket,now>=180000?180:now/1000,ok?ALL_OK:0);
	if (rc!=WAIT) t->finished=true;
	return rc==ROLLBACK && !ab_consumed(&t->img) ? UNCERTAIN:rc;
}

enum result health_sample(struct gate *g,const unsigned char sig[64])
{
	FILE *f=fopen("/rom/etc/xr-health.pub","r");
	EVP_PKEY *key=f ? PEM_read_PUBKEY(f,NULL,NULL,NULL):NULL;
	if (f) fclose(f);
	unsigned local=local_status(g),left=watchdog_left();
	enum result rc=sample(g,milliseconds(),left,local,key,sig);
	EVP_PKEY_free(key);
	return rc;
}

enum result health_sample_local(struct gate *g,bool force_confirm)
{
	unsigned local=local_status(g)|local_services_ok();
	unsigned left=watchdog_left();
	uint64_t now=milliseconds();
	g->local_mode=true;
	if (force_confirm && g->fed && now>=g->fed && now-g->fed<=8000 &&
	    (local&AUTO_LOCAL_OK)==AUTO_LOCAL_OK && now>=60000 && now<180000) {
		g->trial.trial_only=false;
		g->since=now-60000;
		if (!g->since) g->since=1;
		g->trial.tracking=true;
		g->trial.first=(uint32_t)(now/1000-60);
	}
	return sample(g,now,left,local,NULL,NULL);
}

unsigned health_probe_now(unsigned *wdt_left,bool require_trial_arm)
{
	struct gate tmp={0};
	(void)local_status(&tmp);
	unsigned mask=local_status(&tmp)|local_services_ok();
	unsigned left=watchdog_left_mode(require_trial_arm);
	if (wdt_left) *wdt_left=left;
	return mask;
}
