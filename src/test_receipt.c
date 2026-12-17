// SPDX-License-Identifier: GPL-2.0-or-later
/* No UBI or network. Exercise the actual runner's wire verifier. */
#include "ab_health.c"
#include <assert.h>
int main(void)
{
	struct gate gate={0};
	unsigned char sig[64];
	FILE *pem=fopen("health.pem","r");
	assert(pem);
	EVP_PKEY *pk=PEM_read_PUBKEY(pem,NULL,NULL,NULL);
	fclose(pem);
	assert(pk && fread(&gate.challenge,1,sizeof(gate.challenge),stdin)==109 &&
	       fread(sig,1,64,stdin)==64 && fgetc(stdin)==EOF);
	assert(signed_ok(&gate,pk,sig));
	for (size_t i=0;i<sizeof(gate.challenge);i++) {
		((unsigned char *)&gate.challenge)[i]^=1;
		assert(!signed_ok(&gate,pk,sig));
		((unsigned char *)&gate.challenge)[i]^=1;
	}
	EVP_PKEY_free(pk);
	puts("PASS NAS witness signature and 109 single-byte mutations");
}
