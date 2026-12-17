// SPDX-License-Identifier: GPL-2.0-or-later
#include "ab_admit.h"
#include <libfdt.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <string.h>

static bool prop(const void *f, int node, const char *key, const char *s)
{
	int len;
	const char *v=fdt_getprop(f,node,key,&len);
	return v && len==(int)strlen(s)+1 && !memcmp(v,s,len);
}

static uint32_t cell(const void *f, int node, const char *name)
{
	int len;
	const fdt32_t *v=fdt_getprop(f,node,name,&len);
	return v && len==4 ? fdt32_to_cpu(*v):0;
}

static bool digest(const void *data,size_t n,const void *expected)
{
	unsigned char hash[32];
	return EVP_Digest(data,n,hash,NULL,EVP_sha256(),NULL)==1 &&
	       !memcmp(hash,expected,sizeof(hash));
}

/* Only the fixed external-data layout emitted by this project's mkits. */
int ab_check_fit(const unsigned char *src, size_t len, char slot)
{
	static const struct {const char *role,*node,*type;} parts[]={
		{"kernel","kernel-1","kernel"},{"fdt","fdt-1","flat_dt"},
		{"loadables","rootfs-1","filesystem"}
	};
	if (!src || len<4096 || len>67108864 || (slot!='a' && slot!='b') ||
	    fdt_check_full(src,len) || fdt_totalsize(src)>4096) return -1;
	int conf=fdt_path_offset(src,"/configurations");
	int cfg=fdt_subnode_offset(src,conf,"config-1");
	int images=fdt_path_offset(src,"/images");
	if (conf<0 || cfg<0 || images<0 || !prop(src,conf,"default","config-1") ||
	    !prop(src,cfg,"description",slot=='a'?"OpenWrt XR1710G-LAB-A":"OpenWrt XR1710G-LAB-B"))
		return -1;
	size_t next=4096;
	const void *dt=NULL;
	for (unsigned i=0;i<3;i++) {
		int node=fdt_subnode_offset(src,images,parts[i].node);
		if (node<0 || !prop(src,cfg,parts[i].role,parts[i].node) ||
		    !prop(src,node,"type",parts[i].type) ||
		    fdt_getprop(src,node,"data",NULL) || fdt_getprop(src,node,"data-offset",NULL))
			return -1;
		uint32_t pos=cell(src,node,"data-position"), n=cell(src,node,"data-size");
		if (pos!=next || !n || pos>len || n>len-pos) return -1;
		next=(pos+(size_t)n+4095)&~(size_t)4095;
		int hash=fdt_subnode_offset(src,node,"hash-2"), size;
		if (hash<0 || !prop(src,hash,"algo","sha256")) return -1;
		const void *v=fdt_getprop(src,hash,"value",&size);
		if (!v || size!=32 || !digest(src+pos,n,v)) return -1;
		if (i==1) {
			dt=src+pos;
			if (fdt_check_full(dt,n) || fdt_totalsize(dt)!=n) return -1;
		}
	}
	if (next!=len || fdt_node_check_compatible(dt,0,"gemtek,xr1710g")) return -1;
	int chosen=fdt_path_offset(dt,"/chosen");
	int vol=fdt_path_offset(dt,"/soc/spi@1fa10000/nand@0/partitions/partition@700000/volumes/ubi-volume-fit");
	char args[160];
	snprintf(args,sizeof(args),"console=ttyS0,115200 earlycon ubi.block=0,fit_%c root=/dev/fit0 rootwait fstools_overlay_name=data_%c",slot,slot);
	if (chosen<0 || vol<0 || !cell(dt,chosen,"rootdisk") ||
	    cell(dt,chosen,"rootdisk")!=fdt_get_phandle(dt,vol) ||
	    cell(dt,vol,"volid")!=(slot=='a'?6u:8u) ||
	    !prop(dt,vol,"volname",slot=='a'?"fit_a":"fit_b") ||
	    !prop(dt,chosen,"xr-slot",slot=='a'?"a":"b") ||
	    !prop(dt,chosen,"bootargs",args) ||
	    !prop(dt,chosen,"bootargs-append"," ubi.fm_autoconvert=1")) return -1;
	return 0;
}

int ab_admit(const uint8_t key[32], const struct permit *sig,
	     const struct image *img, const unsigned char *src, size_t len)
{
	if (!key || !sig || !img || !src || len!=img->bytes || len>67108864 ||
	    len<4096 || (img->slot!='a' && img->slot!='b')) return -1;
	char msg[192];
	int n=snprintf(msg,sizeof(msg),"gemtek,xr1710g\nab1\nxr-ab-t1\nconfig-v1\n%c\n%u\n",
		       img->slot,img->bytes);
	if (n<=0 || (size_t)n+32>sizeof(msg)) return -1;
	memcpy(msg+n,img->sha,32);
	EVP_PKEY *pk=EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519,NULL,key,32);
	EVP_MD_CTX *ctx=EVP_MD_CTX_new();
	bool ok=pk && ctx && EVP_DigestVerifyInit(ctx,NULL,NULL,NULL,pk)==1 &&
		EVP_DigestVerify(ctx,sig->signature,64,(unsigned char *)msg,n+32)==1;
	EVP_MD_CTX_free(ctx);
	EVP_PKEY_free(pk);
	if (!ok || !digest(src,len,img->sha)) return -1;
	return ab_check_fit(src,len,img->slot);
}
