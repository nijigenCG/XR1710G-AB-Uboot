// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "ab_admit.h"
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>

int main(void)
{
	umask(0077);
	int src=open("fixture/etc",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
	assert(src>=0 && !mkdir("upper",0700));
	int to=open("upper",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
	assert(to>=0 && ab_config(src,src,true));
	assert(!ab_config(src,to,true) && !ab_config(src,to,false));
	assert(ab_config(src,to,true));
	assert(access("upper/etc/config/ubootenv",F_OK));
	assert(access("upper/etc/config/fstab",F_OK));
	assert(access("upper/etc/rc.local",F_OK));
	assert(access("upper/etc/uci-defaults",F_OK));
	assert(access("upper/etc/crontabs",F_OK));
	assert(access("upper/etc/fw_env.config",F_OK));
	struct stat st;
	assert(!fstat(to,&st) && (st.st_mode&07777)==0755);
	assert(!stat("upper/etc",&st) && (st.st_mode&07777)==0755);
	assert(!stat("upper/etc/shadow",&st) && (st.st_mode&07777)==0600);
#ifdef XR_PREPARE_DATA
	assert(!mkdir("work",0700));
	assert(!symlink("2",".fs_state"));
#else
	assert(!fchmod(to,0700) && ab_config(src,to,false));
	assert(!fchmod(to,0755) && !ab_config(src,to,false));
	assert(!unlink("upper/etc/config/wireless"));
	assert(!symlink("/dev/null","upper/etc/config/wireless"));
	assert(ab_config(src,to,false));
#endif
	close(src);
	close(to);
	puts("PASS 21 selected files, byte readback, no overwrite and exclusions");
}
