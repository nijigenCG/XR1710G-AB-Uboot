// SPDX-License-Identifier: GPL-2.0-or-later
// Host test for the exact XR3 callback branches, no network or flash.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>
typedef uint8_t u8, u8_t;
typedef uint16_t u16_t;
typedef uint32_t u32;
typedef int err_t;
#define ERR_OK 0
#define ERR_ARG (-16)
#define XR_NET_LAB 1
#define LWIP_HTTPD_POST_MANUAL_WND 1
#define strlcpy(dst,src,n) snprintf(dst,n,"%s",src)
struct pbuf { struct pbuf *next; u8 *payload; u16_t len,tot_len; };
static int freed;
static unsigned acked;
static void pbuf_free(struct pbuf *p) { assert(p); freed++; }
static void httpd_post_data_recved(void *c,u16_t n) { assert(c); acked+=n; }
#include "xr3_callbacks.h"
static int c,other;
static char path[64];
static u8 wnd;
static int begin(void *owner,const char *uri,int len)
{
	wnd=1;
	return httpd_post_begin(owner,uri,NULL,0,len,path,sizeof(path),&wnd);
}
static void finish(void *owner,bool pass)
{
	httpd_post_finished(owner,path,sizeof(path));
	assert(!strcmp(path,pass?"/xr3-ok":"/fail.html"));
}
static void transfer(int corrupt)
{
	u8 buf[2900];
	assert(!begin(&c,"/xr3-test",XR_BYTES) && !wnd);
	acked=0;
	while (acked<XR_BYTES) {
		unsigned n=XR_BYTES-acked;
		if(n>sizeof(buf)) n=sizeof(buf);
		for(unsigned i=0;i<n;i++) buf[i]=(u8)(acked+i);
		if(corrupt && !acked) buf[23]^=1;
		struct pbuf b={NULL,buf+n/2,n-n/2,n-n/2},a={&b,buf,n/2,n};
		unsigned old=acked;
		assert(!httpd_post_receive_data(&c,&a) && acked==old+n);
	}
	finish(&c,!corrupt);
	assert(!xr_owner);
}
int main(void)
{
	assert(begin(&c,"/upload/firmware",XR_BYTES)==ERR_ARG);
	assert(begin(&c,"/upload/uboot",XR_BYTES)==ERR_ARG);
	assert(begin(&c,"/xr3-test",XR_BYTES-1)==ERR_ARG);
	assert(begin(&c,"/xr3-test",XR_BYTES+1)==ERR_ARG);
	assert(!begin(&c,"/xr3-test",XR_BYTES));
	assert(begin(&other,"/xr3-test",XR_BYTES)==ERR_ARG);
	struct pbuf b={NULL,(u8*)"abc",3,3};
	assert(httpd_post_receive_data(&other,&b)==ERR_ARG && freed==1);
	finish(&other,false);
	assert(xr_owner==&c);
	finish(&c,false);
	transfer(0);
	transfer(1);
	assert(!begin(&c,"/xr3-test",XR_BYTES));
	xr_bytes=XR_BYTES-1;
	assert(!httpd_post_receive_data(&c,&b) && xr_bad);
	finish(&c,false);
	transfer(0);
	return 0;
}
