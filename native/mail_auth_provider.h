/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* Optional native provider; compiled into mail_auth.c with NOEMAILER_MAIL_AUTH. */
#include <sys/types.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <spf2/spf.h>
#include <opendkim/dkim.h>
#include "dmarc.h"
static const unsigned char*eol(const unsigned char*p,const unsigned char*end){while(end-p>=2){if(p[0]==13&&p[1]==10)return p;p++;}return NULL;}
/* Accept a single bare From or display-name <bare-address>; reject ambiguous forms. */
static int author_domain(const unsigned char*raw,size_t n,char out[254],int*signatures){
 const unsigned char*p=raw,*end=raw+n;int count=0;*signatures=0;
 while(p<end){const unsigned char*e=eol(p,end);if(!e)return 0;if(e==p)return count==1;
  const unsigned char*next=e+2;while(next<end&&(*next==' '||*next=='\t')){const unsigned char*x=eol(next,end);if(!x)return 0;next=x+2;}
  if(e-p>=15&&!strncasecmp((const char*)p,"DKIM-Signature:",15))++*signatures;
  if(e-p>=5&&!strncasecmp((const char*)p,"From:",5)){
   if(++count!=1||next!=e+2||e-p>998)return 0;
   char value[999];size_t len=(size_t)(e-p-5);memcpy(value,p+5,len);value[len]=0;char*s=value;while(*s==' '||*s=='\t')s++;char*last=s+strlen(s);while(last>s&&(last[-1]==' '||last[-1]=='\t'))*--last=0;
   char*angle=strchr(s,'<');if(angle){if(last<=angle+1||last[-1]!='>'||strchr(angle+1,'<'))return 0;*--last=0;s=angle+1;}
   char*at=strchr(s,'@');if(!at||at==s||strchr(at+1,'@')||!mail_dmarc_domain(at+1))return 0;
   for(char*q=s;q<at;q++)if(!isalnum((unsigned char)*q)&&!strchr(".!#$%&'*+-/=?^_{|}~",*q))return 0;
   strcpy(out,at+1);
  }
  p=next;
 }
 return 0;
}
static const char*spf_result(const char*ip,const char*sender,const char*helo){
 SPF_server_t*server=SPF_server_new(SPF_DNS_CACHE,0);if(!server)return "temperror";
 SPF_request_t*request=SPF_request_new(server);SPF_response_t*response=NULL;const char*result="temperror";
 if(request){int bad=strchr(ip,':')?SPF_request_set_ipv6_str(request,ip):SPF_request_set_ipv4_str(request,ip);
  if(!bad&&!SPF_request_set_helo_dom(request,helo)&&!SPF_request_set_env_from(request,sender)){
   SPF_request_query_mailfrom(request,&response);
   if(response){switch(SPF_response_result(response)){case SPF_RESULT_PASS:result="pass";break;case SPF_RESULT_FAIL:result="fail";break;case SPF_RESULT_SOFTFAIL:result="softfail";break;case SPF_RESULT_NEUTRAL:result="neutral";break;case SPF_RESULT_NONE:result="none";break;case SPF_RESULT_PERMERROR:result="permerror";break;default:break;}}}}
 if(response)SPF_response_free(response);
 if(request)SPF_request_free(request);
 SPF_server_free(server);return result;
}
static int aligned(const char*author,const MailDmarcWalk*walk,const char*d,char mode){
 if(!mail_dmarc_domain(d))return 0;
 if(!strcasecmp(author,d))return 1;
 if(mode=='s')return 0;
 MailDmarcWalk other;int r=mail_dmarc_walk(d,mail_dmarc_dns,NULL,&other);return r<0?-1:!strcasecmp(walk->org,other.org);
}
int noemailerAuthAvailable(void){return 1;}
int noemailerAuthEvaluate(const unsigned char*raw,size_t n,const char*ip,const char*sender,const char*helo,char*out,size_t cap){
 if(!raw||!out||!cap||n>2097152)return 0;
 char author[254];int sigs=0;
 if(!author_domain(raw,n,author,&sigs)||sigs>8){snprintf(out,cap,"spf=not-evaluated; dkim=not-evaluated; dmarc=indeterminate");return 0;}
 MailDmarcWalk walk;int policy=mail_dmarc_walk(author,mail_dmarc_dns,NULL,&walk);
 const char*spf=spf_result(ip,sender,helo);const char*envelope=*sender?strrchr(sender,'@'):NULL;envelope=envelope?envelope+1:helo;
 int spf_aligned=policy>0&&!strcmp(spf,"pass")?aligned(author,&walk,envelope,walk.policy.aspf):0;
 int dkim_aligned=0,dkim_unknown=0,valid=0;
 if(sigs){DKIM_LIB*lib=dkim_init(NULL,NULL);DKIM*dk=NULL;DKIM_STAT st;
  if(lib){unsigned timeout=3;dkim_options(lib,DKIM_OP_SETOPT,DKIM_OPTS_TIMEOUT,&timeout,sizeof timeout);dk=dkim_verify(lib,(const unsigned char*)"noemailer",NULL,&st);}
  if(dk){const unsigned char*p=raw,*end=raw+n;
   while(p<end){const unsigned char*e=eol(p,end);if(!e){dkim_unknown=1;break;}if(e==p){p=e+2;break;}const unsigned char*next=e+2,*last=e;
    while(next<end&&(*next==' '||*next=='\t')){last=eol(next,end);if(!last){dkim_unknown=1;break;}next=last+2;}if(dkim_unknown)break;
    if(dkim_header(dk,(unsigned char*)p,(size_t)(last-p))!=DKIM_STAT_OK){dkim_unknown=1;break;}p=next;}
   if(!dkim_unknown){st=dkim_eoh(dk);if(st==DKIM_STAT_OK&&dkim_body(dk,(unsigned char*)p,(size_t)(end-p))==DKIM_STAT_OK){bool test=false;st=dkim_eom(dk,&test);
      DKIM_SIGINFO**list=NULL;int count=0;
      if(dkim_getsiglist(dk,&list,&count)==DKIM_STAT_OK&&!test){for(int i=0;i<count&&i<8;i++){DKIM_SIGINFO*s=list[i];unsigned bits=0;dkim_alg_t alg;ssize_t canon=0,limit=0;
       if((dkim_sig_getflags(s)&DKIM_SIGFLAG_PASSED)&&dkim_sig_getbh(s)==DKIM_SIGBH_MATCH&&dkim_sig_getkeysize(s,&bits)==DKIM_STAT_OK&&bits>=1024&&dkim_sig_getsignalg(s,&alg)==DKIM_STAT_OK&&alg==DKIM_SIGN_RSASHA256&&dkim_sig_getcanonlen(dk,s,NULL,&canon,&limit)==DKIM_STAT_OK&&(limit<0||limit>=canon)){
        valid++;const unsigned char*d=dkim_sig_getdomain(s);if(policy>0&&d){int a=aligned(author,&walk,(const char*)d,walk.policy.adkim);if(a>0)dkim_aligned=1;else if(a<0)dkim_unknown=1;}}
       else dkim_unknown=1;}}
      else dkim_unknown=1;
      if(st!=DKIM_STAT_OK&&!valid)dkim_unknown=1;
    }else dkim_unknown=1;}
   dkim_free(dk);
  }else dkim_unknown=1;
  if(lib)dkim_close(lib);
 }
 const char*dmarc=policy<0?"temperror":policy==0?"none":spf_aligned>0||dkim_aligned?"pass":spf_aligned<0||dkim_unknown||!strcmp(spf,"temperror")?"indeterminate":"fail";
 snprintf(out,cap,"spf=%s; dkim=%s; dmarc=%s; policy=%s",spf,valid?"pass":sigs?dkim_unknown?"indeterminate":"fail":"none",dmarc,policy>0?walk.policy.p:"none");return 1;
}
