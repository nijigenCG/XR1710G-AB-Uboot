// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the vendored lwIP parser with just the headers in the first pbuf.
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
typedef uint8_t u8_t;
typedef uint16_t u16_t;
typedef uint32_t u32_t;
typedef int err_t;
struct pbuf { struct pbuf *next; unsigned len; };
struct http_state { unsigned post_content_len_left; };
#define CRLF "\r\n"
#define ERR_OK 0
#define ERR_ARG -16
#define ERR_INPROGRESS -5
#define LWIP_HTTPD_SUPPORT_REQUESTLIST 1
#define LWIP_MIN(a,b) ((a)<(b)?(a):(b))
#define LWIP_CONST_CAST(t,x) ((t)(x))
#define lwip_strnicmp strncasecmp
#define LWIP_DEBUGF(a,b) ((void)0)
#define pbuf_remove_header(p,n) abort()
#define pbuf_ref(p) abort()
#define pbuf_alloc(a,b,c) NULL
#define http_post_rxpbuf(a,b) (abort(),0)
#define http_find_file(a,b,c) (abort(),0)
#define LWIP_HTTPD_URI_BUF_LEN 64
static char http_uri_buf[LWIP_HTTPD_URI_BUF_LEN];
static int received;
static int begin(int n) { received=n; return ERR_OK; }
#define httpd_post_begin(a,b,c,d,n,e,f,g) begin(n)
#include "http_parser.h"

static void check(const char *request, int want)
{
	char data[1024];
	assert(strlen(request) < sizeof(data));
	strcpy(data, request);
	struct http_state state = {0};
	size_t len=strlen(data);
	struct pbuf p={NULL,len};
	char *uri=data+5, *end=strchr(uri,' ');
	assert(end && len<65536);
	*end=0;
	received=-1;
	assert(http_post_request(&p,&state,data,len,uri,end)==want);
	if(want==ERR_OK)
		assert(received==21582131 && state.post_content_len_left==21582131);
	else
		assert(received==-1);
}
int main(void)
{
	char curl[]="POST /xr3-test HTTP/1.0\r\nHost: 192.168.255.1\r\nUser-Agent: curl/8.7.1\r\nAccept: */*\r\nContent-Type: application/octet-stream\r\nContent-Length: 21582131\r\n\r\n";
#ifdef BASELINE
	int final=ERR_ARG;
#else
	int final=ERR_OK;
#endif
	check(curl,final);
	check("POST /xr3-test HTTP/1.1\r\nHost: test\r\ncontent-length:\t21582131\r\n\r\n",final);
	check("POST /xr3-test HTTP/1.0\r\nContent-Length: 21582131\r\nHost: test\r\n\r\n",ERR_OK);
	check("POST /xr3-test HTTP/1.1\r\nHost: test\r\nContent-Length: 21582131\r\nAccept: */*\r\n\r\n",ERR_OK);
	check("POST /xr3-test HTTP/1.1\r\nHost: test\r\n\r\n",ERR_ARG);
	check("POST /xr3-test HTTP/1.1\r\nContent-Length: 21582131\r\n",ERR_INPROGRESS);
	puts("Header order, casing, missing and incomplete headers OK");
	return 0;
}
