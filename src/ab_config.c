// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "ab_admit.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <dirent.h>

/* File descriptor roots are trusted. Never follow a nested symlink or
 * replace a file. A partial staging tree must be discarded by the caller. */
static int file_at(int from,int to,const char *name,bool create)
{
	unsigned char data[8192],copy[8192];
	struct stat st,ds;
	int rc=-1, dst=-1;
	int src=openat(from,name,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
	if (src<0) return -1;
	if (fstat(src,&st) || !S_ISREG(st.st_mode) || st.st_size<1 ||
	    st.st_size>262144 || st.st_nlink!=1) goto out;
	dst=openat(to,name,O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK|
		   (create ? O_CREAT|O_EXCL|O_WRONLY:O_RDONLY),0600);
	if (dst<0 || (create && fchmod(dst,0600)) || fstat(dst,&ds) || !S_ISREG(ds.st_mode) || ds.st_nlink!=1 ||
	    (ds.st_mode&07777)!=0600 || ds.st_uid!=geteuid() ||
	    (!create && ds.st_size!=st.st_size)) goto out;
	for (off_t off=0;off<st.st_size;) {
		ssize_t n=read(src,data,sizeof(data));
		if (n<=0 || n>st.st_size-off) goto out;
		if (create) {
			if (write(dst,data,n)!=n) goto out;
		} else if (read(dst,copy,n)!=n || memcmp(data,copy,n)) goto out;
		off+=n;
	}
	if (read(src,data,1)!=0 || (create && fsync(dst))) goto out;
	rc=0;
out:
	if (dst>=0 && close(dst)) rc=-1;
	close(src);
	return rc;
}

static int group(int from,int to,const char *name,const char *const files[],bool create)
{
	if (create && mkdirat(to,name,0755)) return -1;
	int flags=O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC;
	int src=openat(from,name,flags), dst=openat(to,name,flags);
	int rc=-1;
	if (src<0 || dst<0) goto out;
	for (int i=0;files[i];i++)
		if (file_at(src,dst,files[i],create)) goto out;
	rc=create ? fsync(dst):0;
out:
	if (src>=0) close(src);
	if (dst>=0) close(dst);
	return rc;
}

static bool empty(int fd)
{
	int copy=openat(fd,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
	if (copy<0) return false;
	DIR *d=fdopendir(copy);
	if (!d) { close(copy); return false; }
	struct dirent *e;
	errno=0;
	while ((e=readdir(d)))
		if (strcmp(e->d_name,".") && strcmp(e->d_name,"..")) break;
	bool ok=!e && !errno;
	closedir(d);
	return ok;
}

/* This board's v1 profile. Source is /etc, destination an empty upper/.
 * No creation on the active filesystem in production. */
int ab_config(int etc,int upper,bool create)
{
	static const char *const uci[]={"network","wireless","dhcp","firewall",
		"system","dropbear","uhttpd","rpcd","luci","bridger","fan",
		"npu-monitor","radius","ubihealthd",NULL};
	static const char *const keys[]={"dropbear_ecdsa_host_key","dropbear_ed25519_host_key",
		"dropbear_rsa_host_key",NULL};
	static const char *const radius[]={"clients","users",NULL};
	struct stat a,b;
	if (fstat(etc,&a) || fstat(upper,&b) ||
	    (a.st_dev==b.st_dev && a.st_ino==b.st_ino)) return -1;
#ifndef XR_CONFIG_TEST
	struct stat overlay;
	struct statfs fs;
	if (stat("/overlay",&overlay) || overlay.st_dev==b.st_dev || a.st_dev==b.st_dev ||
	    fstatfs(upper,&fs) || (unsigned long)fs.f_type!=0x24051905UL) return -1;
#endif
	if (create && (!empty(upper) || mkdirat(upper,"etc",0755))) return -1;
	int dest=openat(upper,"etc",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
	if (dest<0) return -1;
	/* These become / and /etc. A private build umask must not block ubusd. */
	int rc=(create && (fchmod(upper,0755) || fchmod(dest,0755))) ||
	       fstat(dest,&a) || fstat(upper,&b) ||
	       (a.st_mode&07777)!=0755 || (b.st_mode&07777)!=0755 ||
	       group(etc,dest,"config",uci,create) ||
	       group(etc,dest,"dropbear",keys,create) ||
	       group(etc,dest,"radius",radius,create) ||
	       file_at(etc,dest,"shadow",create) || file_at(etc,dest,"hosts",create) ||
	       (create && (fsync(dest) || fsync(upper)));
	close(dest);
	if (rc) return -1;
	return create ? ab_config(etc,upper,false):0;
}
