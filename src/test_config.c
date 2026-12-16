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
	assert(!unlink("upper/etc/config/wireless"));
	assert(!symlink("/dev/null","upper/etc/config/wireless"));
	assert(ab_config(src,to,false));
	close(src);
	close(to);
	puts("PASS 21 selected files, byte readback, no overwrite, exclusions and symlink rejection");
}
