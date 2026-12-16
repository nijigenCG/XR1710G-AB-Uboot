// SPDX-License-Identifier: GPL-2.0-or-later
/* Link the real OpenWrt transport. Deliberately never call media_lock. */
#include "ab_ubi.c"
#include <assert.h>
#include <sys/mman.h>

static void test_tail(void)
{
	int fd=memfd_create("env-test",MFD_CLOEXEC);
	assert(fd>=0);
	unsigned char buf[4096];
	memset(buf,0xff,sizeof(buf));
	for (int i=0;i<1142784/4096;i++)
		assert(write(fd,buf,sizeof(buf))==sizeof(buf));
	assert(lseek(fd,0,SEEK_SET)==0);
	assert(pwrite(fd,"x",1,ENV_BYTES-1)==1);
	assert(erased_tail(fd) && lseek(fd,0,SEEK_CUR)==0);
	assert(pwrite(fd,"x",1,ENV_BYTES)==1 && !erased_tail(fd));
	assert(pwrite(fd,buf,1,ENV_BYTES)==1);
	assert(pwrite(fd,"x",1,1142783)==1 && !erased_tail(fd));
	assert(!ftruncate(fd,1142783) && !erased_tail(fd));
	close(fd);
}

int main(void)
{
	struct ubi_vol_info v={
		.dev_num=0, .vol_id=3, .type=UBI_STATIC_VOLUME,
		.alignment=1, .leb_size=126976, .rsvd_lebs=529,
		.rsvd_bytes=529LL*126976, .data_bytes=21639168
	};
	assert(geometry(FIT_A,&v,21639168,false));
	assert(geometry(FIT_B,&v,67108864,true));
	assert(!geometry(FIT_A,&v,21639167,false));
	assert(!geometry(FIT_B,&v,67108865,true));
	assert(!geometry(PRIMARY,&v,ENV_BYTES,true));
	assert(!geometry(FIT_A,&v,4095,true));
	assert(!geometry((enum volume)4,&v,21639168,true));
	v.corrupted=1;
	assert(!geometry(FIT_B,&v,21639168,true));
	v.corrupted=0;
	v.dev_num=1;
	assert(!geometry(FIT_A,&v,21639168,true));
	v.dev_num=0;
	v.rsvd_lebs=528;
	assert(!geometry(FIT_B,&v,21639168,true));
	v.rsvd_lebs=529;
	v.rsvd_bytes=4096;
	assert(!geometry(FIT_B,&v,21639168,true));
	v.type=UBI_DYNAMIC_VOLUME;
	v.rsvd_lebs=1;
	v.rsvd_bytes=v.data_bytes=126976;
	assert(!geometry(PRIMARY,&v,ENV_BYTES,true));
	v.rsvd_lebs=9;
	v.rsvd_bytes=v.data_bytes=1142784;
	test_tail();
	assert(geometry(PRIMARY,&v,ENV_BYTES,false));
	assert(geometry(SECONDARY,&v,ENV_BYTES,true));
	assert(!geometry(PRIMARY,&v,ENV_BYTES-1,true));
	assert(!geometry(FIT_A,&v,ENV_BYTES,true));
	v.leb_size=131072;
	assert(!geometry(SECONDARY,&v,ENV_BYTES,true));
	assert(media_write(FIT_A,NULL,0)<0 && media_read(PRIMARY,NULL,0)<0);
	puts("PASS UBI geometry, type, capacity, length, corruption and closed transport");
}
