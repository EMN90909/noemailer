/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#define LIMIT (25u*1024u*1024u)
/* DKIM simple/simple profile: finalized CRLF ASCII MIME, unique selected fields. */
static int token(const char *s){size_t n=strlen(s);if(!n||n>253)return 0;for(size_t i=0;i<n;i++)if(!isalnum((unsigned char)s[i])&&s[i]!='-'&&s[i]!='.')return 0;return 1;}
static const unsigned char *crlf(const unsigned char *p,const unsigned char *e){while(e-p>=2){if(p[0]==13&&p[1]==10)return p;p++;}return NULL;}
static int equal(const unsigned char *s,size_t n,const char *t){return n==strlen(t)&&strncasecmp((const char*)s,t,n)==0;}
static const char *names[]={"from","to","cc","subject","date","message-id","mime-version","content-type","content-transfer-encoding","reply-to"};
int noemailer_dkim_sign(const unsigned char *raw,size_t n,const char *domain,const char *selector,EVP_PKEY *key,FILE *out){
 if(!raw||!key||!out||!token(domain)||!token(selector)||n<4||n>LIMIT||EVP_PKEY_base_id(key)!=EVP_PKEY_RSA||EVP_PKEY_bits(key)<2048||EVP_PKEY_bits(key)>4096)return 0;
 for(size_t i=0;i<n;i++){unsigned c=raw[i];if(!c||c>127||(c==13&&(i+1==n||raw[i+1]!=10))||(c==10&&(!i||raw[i-1]!=13)))return 0;}
 const unsigned char *end=raw+n,*p=raw,*body=NULL,*start[10]={0};size_t sizes[10]={0};int last=-1,have=0;
 while(p<end){const unsigned char *e=crlf(p,end);if(!e||e-p>998)return 0;if(e==p){body=e+2;break;}
  if(*p==' '||*p=='\t'){if(!have)return 0;if(last>=0)sizes[last]=(size_t)(e+2-start[last]);}
  else {const unsigned char *colon=memchr(p,':',(size_t)(e-p));if(!colon||colon==p)return 0;for(const unsigned char *q=p;q<colon;q++)if(*q<33||*q>126||*q==':')return 0;
   if(equal(p,colon-p,"dkim-signature")||equal(p,colon-p,"bcc"))return 0;
   last=-1;have=1;for(int i=0;i<10;i++)if(equal(p,colon-p,names[i])){if(start[i])return 0;last=i;start[i]=p;sizes[i]=e+2-p;break;}}
  p=e+2;
 }
 if(!body||!start[0])return 0;
 /* Restricted From profile: bare address, no folding/display name. */
 const unsigned char *from=memchr(start[0],':',sizes[0]);if(!from)return 0;from++;while(*from==' '||*from=='\t')from++;
 const unsigned char *fe=start[0]+sizes[0]-2,*at=memchr(from,'@',(size_t)(fe-from));if(!at||at==from||!equal(at+1,fe-at-1,domain))return 0;
 for(const unsigned char *q=from;q<at;q++)if(!isalnum(*q)&&!strchr(".!#$%&'*+-/=?^_`{|}~",*q))return 0;
 for(p=body;p<end;){const unsigned char *e=crlf(p,end);if(!e||e-p>998)return 0;p=e+2;}
 const unsigned char *be=end;while(be-body>=2&&be[-2]==13&&be[-1]==10)be-=2;
 unsigned char digest[32],bh[45];unsigned int dn=0;EVP_MD_CTX *hash=EVP_MD_CTX_new();if(!hash)return 0;
 int ok=EVP_DigestInit_ex(hash,EVP_sha256(),NULL)&&EVP_DigestUpdate(hash,body,(size_t)(be-body))&&EVP_DigestUpdate(hash,"\r\n",2)&&EVP_DigestFinal_ex(hash,digest,&dn);EVP_MD_CTX_free(hash);if(!ok||dn!=32)return 0;EVP_EncodeBlock(bh,digest,32);
 char header[2048],list[256]="";for(int i=0;i<10;i++)if(start[i]){if(*list)strcat(list,":");strcat(list,names[i]);}strcat(list,":from");
 int hn=snprintf(header,sizeof header,"DKIM-Signature: v=1; a=rsa-sha256; c=simple/simple;\r\n d=%s; s=%s;\r\n h=%s;\r\n bh=%s;\r\n b=",domain,selector,list,bh);if(hn<0||hn>=(int)sizeof header)return 0;
 EVP_MD_CTX *ctx=EVP_MD_CTX_new();EVP_PKEY_CTX *pk=NULL;unsigned char sig[512],b64[685];size_t sn=sizeof sig;
 ok=ctx&&EVP_DigestSignInit(ctx,&pk,EVP_sha256(),NULL,key)>0&&EVP_PKEY_CTX_set_rsa_padding(pk,RSA_PKCS1_PADDING)>0;
 for(int i=0;ok&&i<10;i++)if(start[i])ok=EVP_DigestSignUpdate(ctx,start[i],sizes[i])>0;
 if(ok)ok=EVP_DigestSignUpdate(ctx,header,(size_t)hn)>0&&EVP_DigestSignFinal(ctx,sig,&sn)>0;
 EVP_MD_CTX_free(ctx);if(!ok)return 0;int bn=EVP_EncodeBlock(b64,sig,(int)sn);
 return fwrite(header,1,(size_t)hn,out)==(size_t)hn&&fwrite(b64,1,(size_t)bn,out)==(size_t)bn&&fwrite("\r\n",1,2,out)==2&&fwrite(raw,1,n,out)==n&&fflush(out)==0;
}
#ifndef NOEMAILER_LIBRARY
int main(int argc,char **argv){if(argc!=4){fprintf(stderr,"usage: noemailer-dkim DOMAIN SELECTOR KEY.pem < message.eml > signed.eml\n");return 2;}FILE *f=fopen(argv[3],"rb");if(!f)return 2;EVP_PKEY *key=PEM_read_PrivateKey(f,NULL,NULL,NULL);fclose(f);unsigned char *raw=malloc(LIMIT+1);if(!raw){EVP_PKEY_free(key);return 2;}size_t n=fread(raw,1,LIMIT+1,stdin);int ok=!ferror(stdin)&&noemailer_dkim_sign(raw,n,argv[1],argv[2],key,stdout);free(raw);EVP_PKEY_free(key);return ok?0:1;}
#endif
