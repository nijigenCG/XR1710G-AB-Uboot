// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "ab_admit.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <limits.h>

static bool text_is(const char *path,const char *expected)
{
	char buf[512];
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
	if (fd<0) return false;
	ssize_t n=read(fd,buf,sizeof(buf));
	close(fd);
	return n==(ssize_t)strlen(expected) && !memcmp(buf,expected,n);
}

static bool option(const char *list,const char *value)
{
	size_t n=strlen(value);
	while (list && *list) {
		if (!strncmp(list,value,n) && (!list[n] || list[n]==',')) return true;
		list=strchr(list,',');
		if (list) list++;
	}
	return false;
}

static bool mount_table(FILE *fp,char slot,const char *fitdev,
			bool (*check)(const char *,const char *))
{
	char line[4096],dev[32],root[256],path[256],opts[256];
	char fs[32],src[256],super[1024];
	unsigned found=0;
	while (fgets(line,sizeof(line),fp)) {
		char *sep=strstr(line," - ");
		if (!strchr(line,'\n') || !sep ||
		    sscanf(line,"%*u %*u %31s %255s %255s %255s",dev,root,path,opts)!=4 ||
		    sscanf(sep+3,"%31s %255s %1023s",fs,src,super)!=3) return false;
		if (!strcmp(path,"/rom")) {
			if ((found&1) || strcmp(root,"/") || strcmp(fs,"squashfs") ||
			    strcmp(dev,fitdev) || !option(opts,"ro")) return false;
			found|=1;
		} else if (!strcmp(path,"/overlay")) {
			unsigned id;
			char tail,vol[32],name[80],value[16];
			if ((found&2) || strcmp(root,"/") || strcmp(fs,"ubifs") ||
			    !option(opts,"rw") || !option(super,"rw") ||
			    !option(super,"ubi=0") || sscanf(src,"/dev/ubi0_%3u%c",&id,&tail)!=1)
				return false;
			snprintf(vol,sizeof(vol),"vol=%u",id);
			snprintf(name,sizeof(name),"/sys/class/ubi/ubi0_%u/name",id);
			snprintf(value,sizeof(value),"data_%c\n",slot);
			if (!option(super,vol) || !check(name,value)) return false;
			found|=2;
		} else if (!strcmp(path,"/")) {
			if ((found&4) || strcmp(root,"/") || strcmp(fs,"overlay") ||
			    !option(opts,"rw") || !option(super,"lowerdir=/") ||
			    !option(super,"upperdir=/overlay/upper") ||
			    !option(super,"workdir=/overlay/work")) return false;
			found|=4;
		} else if (!strncmp(path,"/rom/",5) || !strncmp(path,"/overlay/",9)) {
			return false;
		}
	}
	return !ferror(fp) && found==7;
}

static bool boot_args(char *cmd,char slot,const char *ticket)
{
	char *save=NULL,block[32],data[40];
	snprintf(block,sizeof(block),"ubi.block=0,fit_%c",slot);
	snprintf(data,sizeof(data),"fstools_overlay_name=data_%c",slot);
	unsigned found=0;
	for (char *p=strtok_r(cmd," \t\n",&save);p;p=strtok_r(NULL," \t\n",&save)) {
		unsigned bit;
		if (!strncmp(p,"ubi.block=",10)) {
			if (strcmp(p,block)) return false;
			bit=1;
		} else if (!strncmp(p,"root=",5)) {
			if (strcmp(p,"root=/dev/fit0")) return false;
			bit=2;
		} else if (!strncmp(p,"fstools_overlay_name=",21)) {
			if (strcmp(p,data)) return false;
			bit=4;
		} else if (!strncmp(p,"xr_trial=",9)) {
			if (!ticket || strlen(ticket)!=32 || strcmp(p+9,ticket)) return false;
			bit=8;
		} else continue;
		if (found&bit) return false;
		found|=bit;
	}
	return found==(ticket?15u:7u);
}

int ab_live(char slot,const char *ticket)
{
	char cmd[4096],path[PATH_MAX],name[128],want[16],dev[32],extra;
	if (slot!='a' && slot!='b') return -1;
	FILE *fp=fopen("/proc/cmdline","r");
	if (!fp) return -1;
	bool ok=fgets(cmd,sizeof(cmd),fp) && strchr(cmd,'\n') && boot_args(cmd,slot,ticket);
	fclose(fp);
	if (!ok || !realpath("/sys/devices/platform/fitblk/lower_dev",path)) return -1;
	char *leaf=strrchr(path,'/');
	unsigned id;
	if (!leaf || sscanf(leaf,"/ubiblock0_%3u%c",&id,&extra)!=1) return -1;
	snprintf(name,sizeof(name),"/sys/class/ubi/ubi0_%u/ubiblock0_%u",id,id);
	char resolved[PATH_MAX];
	if (!realpath(name,resolved) || strcmp(path,resolved)) return -1;
	snprintf(name,sizeof(name),"/sys/class/ubi/ubi0_%u/name",id);
	snprintf(want,sizeof(want),"fit_%c\n",slot);
	if (!text_is(name,want)) return -1;
	fp=fopen("/sys/block/fit0/dev","r");
	if (!fp) return -1;
	ok=fscanf(fp,"%31[0-9:]",dev)==1;
	fclose(fp);
	if (!ok || !(fp=fopen("/proc/self/mountinfo","r"))) return -1;
	ok=mount_table(fp,slot,dev,text_is);
	fclose(fp);
	return ok?0:-1;
}
