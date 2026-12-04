/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _DEFAULT_SOURCE
#include "dmarc.h"
#include <arpa/nameser.h>
#include <resolv.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
int mail_dmarc_domain(const char*s){
 if(!s||!*s||strlen(s)>253)return 0;
 size_t label=0;
 for(size_t i=0;s[i];i++){unsigned char c=s[i];if(c=='.'){if(!label||s[i-1]=='-')return 0;label=0;}else if(c>=128||(!isalnum(c)&&c!='-')||(!label&&c=='-')||++label>63)return 0;}
 return label&&s[strlen(s)-1]!='-';
}
static char*trim(char*s){while(*s==' '||*s=='\t')s++;char*e=s+strlen(s);while(e>s&&(e[-1]==' '||e[-1]=='\t'))*--e=0;return s;}
static int policy(char*dst,const char*s){if(strcmp(s,"none")&&strcmp(s,"quarantine")&&strcmp(s,"reject"))return 0;strcpy(dst,s);return 1;}
int mail_dmarc_parse(const char*raw,MailDmarcRecord*out){
 if(!raw||!out||strlen(raw)>4096)return 0;
 char buf[4097];strcpy(buf,raw);memset(out,0,sizeof *out);out->aspf=out->adkim='r';unsigned seen=0;
 char*save=NULL,*field=strtok_r(buf,";",&save);if(!field||strcmp(trim(field),"v=DMARC1"))return 0;
 while((field=strtok_r(NULL,";",&save))){field=trim(field);if(!*field)continue;char*eq=strchr(field,'=');if(!eq)return 0;*eq=0;char*k=trim(field),*v=trim(eq+1);unsigned bit=0;
  if(!strcmp(k,"v"))return 0;
  if(!strcmp(k,"p")){bit=1;if(!policy(out->p,v))return 0;}
  else if(!strcmp(k,"sp")){bit=2;if(!policy(out->sp,v))return 0;}
  else if(!strcmp(k,"np")){bit=4;if(!policy(out->np,v))return 0;}
  else if(!strcmp(k,"aspf")){bit=8;if(strlen(v)!=1||(*v!='s'&&*v!='r'))return 0;out->aspf=*v;}
  else if(!strcmp(k,"adkim")){bit=16;if(strlen(v)!=1||(*v!='s'&&*v!='r'))return 0;out->adkim=*v;}
  else if(!strcmp(k,"psd")){bit=32;if(strlen(v)!=1||(*v!='y'&&*v!='n'&&*v!='u'))return 0;out->psd=*v;}
  if(bit&&(seen&bit))return 0;
  seen|=bit;
 }
 /* Conservative receiver profile: require explicit assessment policy. */
 return !!(seen&1);
}
static int labels(const char*s){int n=1;for(;*s;s++)if(*s=='.')n++;return n;}
static const char*below(const char*original,const char*parent){
 const char*p=original;while(*p){const char*d=strchr(p,'.');if(!d)return NULL;if(!strcasecmp(d+1,parent))return p;p=d+1;}return NULL;
}
int mail_dmarc_walk(const char*domain,MailDmarcLookup lookup,void*ctx,MailDmarcWalk*out){
 if(!mail_dmarc_domain(domain)||!lookup||!out)return -1;
 memset(out,0,sizeof *out);char original[254];size_t n=strlen(domain);for(size_t i=0;i<=n;i++)original[i]=(char)tolower((unsigned char)domain[i]);
 strcpy(out->org,original);const char*p=original;int exact=0;
 for(int count=0;count<8;count++){
  MailDmarcRecord r;int found=lookup(p,&r,ctx);if(found<0)return -1;
  if(found){
   if(count==0){exact=1;out->policy=r;strcpy(out->policy_domain,p);}
   else if(!exact&&(r.psd!='y'||!out->policy_domain[0])){out->policy=r;strcpy(out->policy_domain,p);}
   if(r.psd=='n'){strcpy(out->org,p);break;}
   if(r.psd=='y'){if(count==0)return -1;const char*b=below(original,p);if(!b)return -1;strcpy(out->org,b);break;}
   strcpy(out->org,p);
  }
  const char*d=strchr(p,'.');if(!d)break;p=d+1;
  while(labels(p)>7){d=strchr(p,'.');if(!d)break;p=d+1;}
 }
 return out->policy_domain[0]?1:0;
}
int mail_dmarc_dns(const char*domain,MailDmarcRecord*out,void*ctx){
 (void)ctx;if(!mail_dmarc_domain(domain))return -1;
 char name[264];int len=snprintf(name,sizeof name,"_dmarc.%s.",domain);if(len<0||len>=(int)sizeof name)return -1;
 struct __res_state resolver;memset(&resolver,0,sizeof resolver);if(res_ninit(&resolver))return -1;resolver.retrans=2;resolver.retry=1;
 unsigned char packet[65536];int n=res_nquery(&resolver,name,ns_c_in,ns_t_txt,packet,sizeof packet);int err=resolver.res_h_errno;res_nclose(&resolver);
 if(n<0)return err==HOST_NOT_FOUND||err==NO_DATA?0:-1;
 if(n>(int)sizeof packet)return -1;
 ns_msg msg;if(ns_initparse(packet,n,&msg)<0||ns_msg_getflag(msg,ns_f_tc))return -1;
 int hits=0;MailDmarcRecord selected;
 for(int i=0;i<ns_msg_count(msg,ns_s_an);i++){ns_rr rr;if(ns_parserr(&msg,ns_s_an,i,&rr)<0)return -1;if(ns_rr_type(rr)!=ns_t_txt||ns_rr_class(rr)!=ns_c_in)continue;
  const unsigned char*p=ns_rr_rdata(rr);size_t left=ns_rr_rdlen(rr),used=0;char txt[4097];
  while(left){unsigned k=*p++;left--;if(k>left||used+k>=sizeof txt||memchr(p,0,k))return -1;memcpy(txt+used,p,k);used+=k;p+=k;left-=k;}txt[used]=0;
  char*start=trim(txt);if(strncmp(start,"v=DMARC1",8)||(start[8]&&start[8]!=';'&&start[8]!=' '&&start[8]!='\t'))continue;
  hits++;if(hits>1)return 0;if(!mail_dmarc_parse(start,&selected))return 0;
 }
 if(hits==1){*out=selected;return 1;}return 0;
}
