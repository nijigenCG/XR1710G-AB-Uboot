// SPDX-License-Identifier: GPL-2.0-or-later
/* Compile the actual command with mock UBI, reset and environment backends. */
#define XR_HOST_TEST
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <setjmp.h>
enum { ENV_INVALID, ENV_VALID, ENV_REDUND };
static struct globals { int env_valid; } g, *gd = &g;
static const char *sha;
static const char *stable, *pending, *tries, *token, *layout;
static int saves, fail, copies[3], success, count, cases, starting;
static char path[8], args[256], loaded;
static jmp_buf reset;

static const char *env_get(const char *key)
{
	if (!strcmp(key,"xr_sha256")) return sha;
	if (!strcmp(key,"xr_layout")) return layout;
	if (!strcmp(key,"xr_confirmed")) return stable;
	if (!strcmp(key,"xr_pending")) return pending;
	if (!strcmp(key,"xr_tries")) return tries;
	if (!strcmp(key,"xr_ticket")) return token;
	return NULL;
}
static int env_set(const char *key, const char *value)
{
	if (!strcmp(key,"bootargs")) {
		assert(strlen(value)<sizeof(args));
		strcpy(args,value);
		return 0;
	}
	assert(!strcmp(key,"xr_tries") && !strcmp(value,"0"));
	if (fail==1) return 1;
	tries="0";
	return 0;
}
static int env_save(void)
{
	assert(++saves<=2);
	if (fail==saves+1) return 1;
	g.env_valid=3-g.env_valid;
	copies[g.env_valid]=0;
	return 0;
}
static int env_reload(void)
{
	if (fail==14) sha=NULL;
	if (fail==saves+3) return 1;
	if (fail==saves+5) g.env_valid=3-g.env_valid;
	if (fail==saves+7) token="cccccccccccccccccccccccccccccccc";
	if (fail==saves+9) tries="1";
	return 0;
}
static int run_command(const char *cmd, int flags)
{
	assert(!flags);
	if (!strcmp(cmd,"ubi part ubi")) return fail==12;
	if (!strcmp(cmd,"bootm 0x81800000#config-1")) {
		if (loaded==success) longjmp(reset,1);
		return 1;
	}
	if (!strcmp(cmd,"ubi read 0x81800000 fit_a")) loaded='a';
	else if (!strcmp(cmd,"ubi read 0x81800000 fit_b")) loaded='b';
	else { assert(!strcmp(cmd,"ubi read 0x81800000 fit")); loaded='r'; }
	assert(count<3);
	path[count++]=loaded;
	if (loaded=='r') assert(strstr(args,"rdinit=/init") && !strstr(args,"ubi.block"));
	else {
		assert(strstr(args,loaded=='a'?"ubi.block=0,fit_a ":"ubi.block=0,fit_b "));
		assert(strstr(args,loaded=='a'?"fstools_overlay_name=data_a":"fstools_overlay_name=data_b"));
	}
	if (loaded!='r' && loaded!=*stable) {
		assert(!copies[1] && !copies[2] && saves==2);
		assert(strstr(args,"xr_trial=0123456789abcdef0123456789abcdef"));
	} else assert(!strstr(args,"xr_trial="));
	return fail==13 && count==1;
}
static int read_fit(const char *name, const char *expected)
{
	char line[64];
	assert(!!expected == !!strstr(args,"xr_trial="));
	assert(!!expected == !!strstr(args," airoha_wdt.trial_arm=1 watchdog.open_timeout=90"));
	snprintf(line,sizeof(line),"ubi read 0x81800000 %s",name);
	return run_command(line,0);
}
#include "xrboot.c"
static void init(int b, int fault)
{
	sha="abababababababababababababababababababababababababababababababab";
	g.env_valid=starting;
	stable=b?"b":"a"; pending=b?"a":"b";
	layout="ab1"; tries="1"; token="0123456789abcdef0123456789abcdef";
	copies[starting]=1; copies[3-starting]=0;
	success=0; fail=fault;
}
static void check(const char *expected, int writes)
{
	cases++; count=saves=0; memset(path,0,sizeof(path));
	if (!setjmp(reset)) assert(xr_boot()==1);
	assert(!strcmp(expected,path));
	assert(saves==writes);
}
int main(void)
{
	for (starting=1;starting<=2;starting++) for (int b=0;b<2;b++) {
		const char *normal=b?"br":"ar", *trial=b?"abr":"bar";
		for (int f=1;f<=11;f++) {
			init(b,f); check(normal,f==1?0:(f%2?2:1));
		}
		init(b,14); check(normal,1);
		init(b,0); sha=NULL; check(normal,0);
		init(b,0); sha="bad"; check(normal,0);
		init(b,12); check("",0);
		init(b,13); check(trial,2);
		init(b,0); check(trial,2);
		init(b,0); success=*pending; check(pending,2);
		/* Reset with either copy after an unconfirmed handoff. */
		for (int i=1;i<=2;i++) {
			g.env_valid=i; tries=copies[i]?"1":"0";
			success=*stable; check(stable,0);
		}
		init(b,0); pending=stable; check(normal,0);
		init(b,0); token=NULL; check(normal,0);
		init(b,0); token="0123456789abcdef0123456789abcde;"; check(normal,0);
		init(b,0); tries="01"; check(normal,0);
		init(b,0); layout=NULL; check("r",0);
		init(b,0); stable="?"; check("r",0);
		init(b,0); g.env_valid=ENV_INVALID; check("r",0);
	}
	unsigned char digest[32];
	memset(digest,0xab,sizeof(digest));
	assert(digest_matches(digest,sha));
	digest[31]^=1;
	assert(!digest_matches(digest,sha));
	assert(!volume_ok(0,0,"fit_a"));
	assert(!volume_ok(4096,1,"fit_b"));
	assert(!volume_ok(67108865,0,"fit_a"));
	assert(!volume_ok(33554433,0,"fit"));
	assert(volume_ok(67108864,0,"fit_b"));
	assert(!label_ok("fit_b","OpenWrt XR1710G-LAB-A",sizeof("OpenWrt XR1710G-LAB-A")));
	assert(!label_ok("fit",NULL,-1));
	assert(label_ok("fit_a","OpenWrt XR1710G-LAB-A",sizeof("OpenWrt XR1710G-LAB-A")));
	puts("PASS 8 volume and label checks");
	printf("PASS %d boot scenarios (mock storage and reset)\n",cases);
}
