/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <openssl/pem.h>
#include <openssl/evp.h>
int noemailer_dkim_sign(const unsigned char*,size_t,const char*,const char*,EVP_PKEY*,FILE*);
/* Scalar/pointer ABI, deliberately avoids language-specific string/slice layouts. */
ptrdiff_t noemailerDkimSign(const unsigned char *raw,size_t n,const unsigned char *domain,size_t dn,
 const unsigned char *selector,size_t sn,const unsigned char *pem,size_t pn,unsigned char *out,size_t capacity){
 if(!raw||!domain||!selector||!pem||!out||!dn||dn>253||!sn||sn>63||!pn||pn>65536||capacity<2||n>25u*1024u*1024u)return -1;
 if(memchr(domain,0,dn)||memchr(selector,0,sn))return -1;
 char d[254],s[64];memcpy(d,domain,dn);d[dn]=0;memcpy(s,selector,sn);s[sn]=0;
 BIO *bio=BIO_new_mem_buf(pem,(int)pn);if(!bio)return -2;
 EVP_PKEY *key=PEM_read_bio_PrivateKey(bio,NULL,NULL,NULL);BIO_free(bio);if(!key)return -2;
 FILE *file=fmemopen(out,capacity,"wb");if(!file){EVP_PKEY_free(key);return -2;}
 int ok=noemailer_dkim_sign(raw,n,d,s,key,file);long used=ftell(file);if(fclose(file))ok=0;EVP_PKEY_free(key);
 return ok&&used>=0&&(size_t)used<capacity?(ptrdiff_t)used:-3;
}
