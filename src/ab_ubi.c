// SPDX-License-Identifier: GPL-2.0-or-later
/* Linux transport only. No partition creation, resize, erase or raw MTD path. */
#define _GNU_SOURCE
#include "ab_store.h"
#include "ab_env.h"
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <libubi.h>

enum { ENV_LEBS=9, ENV_VOLUME_BYTES=ENV_LEBS*126976 };

static libubi_t ubi;
static int lockfd=-1;

static bool attribute(const char *format, int id, const char *want)
{
	char path[128], value[64];
	int n=snprintf(path,sizeof(path),format,id);
	if (n<0 || (size_t)n>=sizeof(path)) return false;
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
	if (fd<0) return false;
	ssize_t got=read(fd,value,sizeof(value));
	close(fd);
	return got==(ssize_t)strlen(want) && !memcmp(value,want,got);
}

static bool board(void)
{
	struct ubi_dev_info d;
	return attribute("/tmp/sysinfo/board_name",0,"gemtek,xr1710g\n") &&
	       !ubi_get_dev_info1(ubi,0,&d) && d.dev_num==0 && d.mtd_num>=0 &&
	       d.leb_size==126976 && d.min_io_size==2048 &&
	       attribute("/sys/class/mtd/mtd%d/name",d.mtd_num,"ubi\n") &&
	       attribute("/sys/class/mtd/mtd%d/offset",d.mtd_num,"7340032\n") &&
	       attribute("/sys/class/mtd/mtd%d/size",d.mtd_num,"460324864\n");
}

void media_unlock(void)
{
	if (ubi) libubi_close(ubi);
	if (lockfd>=0) close(lockfd);
	lockfd=-1;
	ubi=NULL;
}

int media_lock(void)
{
	if (lockfd>=0) return -1;
	lockfd=open("/var/lock/xr-ab.lock",O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
	if (lockfd<0 || flock(lockfd,LOCK_EX|LOCK_NB) || !(ubi=libubi_open()) ||
	    !board()) {
		media_unlock();
		return -1;
	}
	return 0;
}

static bool geometry(enum volume id, const struct ubi_vol_info *v,
		     size_t bytes, bool writing)
{
	if (v->dev_num || v->vol_id<0 || v->corrupted || v->alignment!=1 ||
	    v->leb_size!=126976 || v->rsvd_bytes<(long long)bytes) return false;
	if (id==PRIMARY || id==SECONDARY)
		return bytes==ENV_BYTES && v->type==UBI_DYNAMIC_VOLUME &&
		       v->rsvd_lebs==ENV_LEBS && v->rsvd_bytes==ENV_VOLUME_BYTES &&
		       v->data_bytes==ENV_VOLUME_BYTES;
	return (id==FIT_A || id==FIT_B) && bytes>=4096 && bytes<=64u*1024*1024 &&
	       v->type==UBI_STATIC_VOLUME && v->rsvd_lebs==529 &&
	       (writing || v->data_bytes==(long long)bytes);
}

/* UBI_IOCVOLUP replaces the whole volume, even for a 16 KiB record.
 * Reject any unexpected trailing data without changing the file offset. */
static bool erased_tail(int fd)
{
	unsigned char buf[8192];
	for (off_t pos=ENV_BYTES; pos<ENV_VOLUME_BYTES;) {
		ssize_t n=pread(fd,buf,sizeof(buf),pos);
		if (n<0 && errno==EINTR) continue;
		if (n<=0) return false;
		for (ssize_t i=0;i<n;i++)
			if (buf[i]!=0xff) return false;
		pos+=n;
	}
	return true;
}

static int volume_fd(enum volume id, size_t bytes, bool writing)
{
	static const char *const names[]={"ubootenv","ubootenv2","fit_a","fit_b"};
	struct ubi_vol_info v, again;
	struct stat st;
	char path[64];
	if (!ubi || (unsigned)id>=4 || !board() ||
	    ubi_get_vol_info1_nm(ubi,0,names[id],&v) || !geometry(id,&v,bytes,writing))
		return -1;
	snprintf(path,sizeof(path),"/dev/ubi0_%d",v.vol_id);
	int fd=open(path,(writing?O_RDWR:O_RDONLY)|O_NOFOLLOW|O_CLOEXEC);
	if (fd<0) return -1;
	if (fstat(fd,&st) || !S_ISCHR(st.st_mode) ||
	    st.st_rdev!=makedev(v.major,v.minor) ||
	    ubi_get_vol_info1(ubi,0,v.vol_id,&again) ||
	    again.vol_id!=v.vol_id || again.major!=v.major || again.minor!=v.minor ||
	    strcmp(again.name,names[id]) || !geometry(id,&again,bytes,writing) ||
	    !attribute("/sys/class/ubi/ubi0_%d/upd_marker",v.vol_id,"0\n") ||
	    ((id==PRIMARY || id==SECONDARY) && !erased_tail(fd))) {
		close(fd);
		return -1;
	}
	return fd;
}

int media_read(enum volume id, void *buf, size_t bytes)
{
	int fd=volume_fd(id,bytes,false);
	if (fd<0) return -1;
	while (bytes) {
		ssize_t n=read(fd,buf,bytes);
		if (n<0 && errno==EINTR) continue;
		if (n<=0) { close(fd); return -1; }
		buf=(unsigned char *)buf+n;
		bytes-=n;
	}
	return close(fd);
}

int media_write(enum volume id, const void *buf, size_t bytes)
{
#ifdef XR_TRIAL_ONLY
	(void)id; (void)buf; (void)bytes;
	return -1;
#else
#ifdef XR_PROMOTE
	if ((id!=PRIMARY && id!=SECONDARY) || bytes!=ENV_BYTES) return -1;
#endif
	if (lockfd<0) return -1;
	int fd=volume_fd(id,bytes,true);
	if (fd<0) return -1;
	/* UBI_IOCVOLUP requires exclusive access. Never fall back to raw writes. */
	if (ubi_update_start(ubi,fd,bytes)) { close(fd); return -1; }
	while (bytes) {
		ssize_t n=write(fd,buf,bytes);
		if (n<0 && errno==EINTR) continue;
		if (n<=0) { close(fd); return -1; }
		buf=(const unsigned char *)buf+n;
		bytes-=n;
	}
	return close(fd);
#endif
}

int media_running(char slot,const char *ticket)
{
	return ab_live(slot,ticket);
}

int media_authorize(const struct permit *permit,const struct image *img,
		    const unsigned char *src,size_t length)
{
	/* Never import a trust anchor supplied alongside an upgrade. */
	unsigned char key[33];
	int fd=open("/rom/etc/xr-ab.pub",O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
	if (fd<0) return -1;
	struct stat st;
	bool ok=!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size==32 &&
		read(fd,key,sizeof(key))==32;
	close(fd);
	return ok ? ab_admit(key,permit,img,src,length) : -1;
}

int media_fit_size(struct image *img)
{
	struct ubi_vol_info v;
	if (!ubi || !img || (img->slot!='a' && img->slot!='b') ||
	    ubi_get_vol_info1_nm(ubi,0,img->slot=='a'?"fit_a":"fit_b",&v) ||
	    v.data_bytes<4096 || v.data_bytes>67108864 ||
	    !geometry(img->slot=='a'?FIT_A:FIT_B,&v,v.data_bytes,false)) return -1;
	img->bytes=v.data_bytes;
	return 0;
}

#ifdef XR_AB_CLI
int media_open_ro(void)
{
	if (ubi || lockfd>=0) return -1;
	if (!(ubi=libubi_open()) || !board()) {
		media_unlock();
		return -1;
	}
	return 0;
}

int media_reset_data_vol(char slot)
{
	if (!ubi || lockfd<0 || (slot!='a' && slot!='b')) return -1;
	const char *name=slot=='a'?"data_a":"data_b";
	int want_id=slot=='a'?7:9;
	struct ubi_vol_info v, again;
	struct stat st;
	char path[64];
	if (!board() || ubi_get_vol_info1_nm(ubi,0,name,&v) ||
	    v.dev_num || v.vol_id!=want_id || v.corrupted || v.alignment!=1 ||
	    v.leb_size!=126976 || v.type!=UBI_DYNAMIC_VOLUME || v.rsvd_lebs!=793)
		return -1;
	snprintf(path,sizeof(path),"/dev/ubi0_%d",v.vol_id);
	int fd=open(path,O_RDWR|O_NOFOLLOW|O_CLOEXEC);
	if (fd<0) return -1;
	if (fstat(fd,&st) || !S_ISCHR(st.st_mode) ||
	    st.st_rdev!=makedev(v.major,v.minor) ||
	    ubi_get_vol_info1(ubi,0,v.vol_id,&again) ||
	    again.vol_id!=v.vol_id || strcmp(again.name,name) ||
	    ubi_update_start(ubi,fd,0)) {
		close(fd);
		return -1;
	}
	return close(fd);
}

int media_data_vol_ok(char slot)
{
	if (!ubi || (slot!='a' && slot!='b')) return -1;
	const char *name=slot=='a'?"data_a":"data_b";
	int want_id=slot=='a'?7:9;
	struct ubi_vol_info v;
	if (!board() || ubi_get_vol_info1_nm(ubi,0,name,&v) ||
	    v.dev_num || v.vol_id!=want_id || v.corrupted || v.alignment!=1 ||
	    v.leb_size!=126976 || v.type!=UBI_DYNAMIC_VOLUME || v.rsvd_lebs!=793 ||
	    !attribute("/sys/class/ubi/ubi0_%d/upd_marker",v.vol_id,"0\n"))
		return -1;
	return 0;
}

int media_fit_info(char slot, long long *bytes, bool *corrupted, bool *updating)
{
	if (!ubi || (slot!='a' && slot!='b')) return -1;
	const char *name=slot=='a'?"fit_a":"fit_b";
	int want_id=slot=='a'?6:8;
	struct ubi_vol_info v;
	if (!board() || ubi_get_vol_info1_nm(ubi,0,name,&v) ||
	    v.dev_num || v.vol_id!=want_id) return -1;
	if (bytes) *bytes=v.data_bytes;
	if (corrupted) *corrupted=v.corrupted!=0;
	if (updating) *updating=!attribute("/sys/class/ubi/ubi0_%d/upd_marker",v.vol_id,"0\n");
	return 0;
}

int media_read_fit_head(char slot, unsigned char buf[4096])
{
	if (!ubi || (slot!='a' && slot!='b')) return -1;
	const char *name=slot=='a'?"fit_a":"fit_b";
	int want_id=slot=='a'?6:8;
	struct ubi_vol_info v;
	char path[64];
	if (!board() || ubi_get_vol_info1_nm(ubi,0,name,&v) ||
	    v.dev_num || v.vol_id!=want_id || v.corrupted || v.data_bytes<4096)
		return -1;
	snprintf(path,sizeof(path),"/dev/ubi0_%d",v.vol_id);
	int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
	if (fd<0) return -1;
	size_t left=4096;
	unsigned char *p=buf;
	while (left) {
		ssize_t n=read(fd,p,left);
		if (n<0 && errno==EINTR) continue;
		if (n<=0) { close(fd); return -1; }
		p+=n;
		left-=(size_t)n;
	}
	return close(fd);
}
#endif
