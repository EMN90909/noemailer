/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "smtp.h"
#include <openssl/evp.h>
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <limits.h>
#include <pthread.h>

extern intptr_t noemailerNetConnect(const uint8_t*,size_t,unsigned,int);
extern int noemailerNetStartTLS(uintptr_t,const uint8_t*,size_t);
extern ptrdiff_t noemailerNetRead(uintptr_t,uint8_t*,size_t);
extern ptrdiff_t noemailerNetWrite(uintptr_t,uint8_t*,size_t);
extern int noemailerNetVerified(uintptr_t);
extern void noemailerNetClose(uintptr_t);

#define LIMIT (25u*1024u*1024u)
static int64_t ms(void) {
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t)) return -1;
    return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}
static int alnum(unsigned char c) {
    return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9');
}
int noemailerSmtpUtf8(const uint8_t* p,size_t n) {
    if(!p&&n)return 0;
    for(size_t i=0;i<n;) {
        unsigned a=p[i++],v=0,min=0,k=0;
        if(a<128)continue;
        if(a>=0xc2&&a<=0xdf){v=a&31;k=1;min=0x80;}
        else if(a>=0xe0&&a<=0xef){v=a&15;k=2;min=0x800;}
        else if(a>=0xf0&&a<=0xf4){v=a&7;k=3;min=0x10000;}
        else return 0;
        if(k>n-i)return 0;
        while(k--){unsigned z=p[i++];if((z&0xc0)!=0x80)return 0;v=(v<<6)|(z&63);}
        if(v<min||v>0x10ffff||(v>=0xd800&&v<=0xdfff))return 0;
    }
    return 1;
}
int noemailerSmtpHas8bit(const uint8_t* p,size_t n) {
    for(size_t i=0;i<n;i++)if(p[i]>=128)return 1;
    return 0;
}
int noemailerSmtpMailbox(const uint8_t* p,size_t n,int allow_empty) {
    if(!n) return allow_empty;
    if(!p||n>254||!noemailerSmtpUtf8(p,n)) return 0;
    size_t at=0;
    while(at<n&&p[at]!='@') {
        unsigned char c=p[at];
        if(c<128&&!alnum(c)&&!strchr("!#$%&'*+-/=?^_\x60{|}~.",c))return 0;
        if(!c|| (c=='.'&&(at==0||p[at-1]=='.'))) return 0;
        at++;
    }
    if(!at||at>64||at+1>=n||p[at-1]=='.')return 0;
    size_t label=0;
    for(size_t i=at+1;i<n;i++) {
        if(p[i]=='.') {
            if(!label||p[i-1]=='-')return 0;
            label=0;
        } else {
            if(!alnum(p[i])&&p[i]!='-')return 0;
            if(!label&&p[i]=='-')return 0;
            if(++label>63)return 0;
        }
    }
    return label&&p[n-1]!='-';
}
static int sendall(uintptr_t h,const uint8_t* p,size_t n,int64_t deadline) {
    while(n) {
        if(ms()<0||ms()>=deadline)return 0;
        ptrdiff_t k=noemailerNetWrite(h,(uint8_t*)p,n);
        if(k<=0||(size_t)k>n)return 0;
        p+=k;n-=(size_t)k;
    }
    return 1;
}
static int line(uintptr_t h,char out[513],int64_t deadline) {
    size_t n=0;
    while(n<512&&ms()>=0&&ms()<deadline) {
        uint8_t ch;
        if(noemailerNetRead(h,&ch,1)!=1)return 0;
        if(ch=='\r') {
            if(noemailerNetRead(h,&ch,1)!=1||ch!='\n')return 0;
            out[n]=0;return 1;
        }
        if(ch=='\n'||!ch||ch>127||n>=510)return 0;
        out[n++]=(char)ch;
    }
    return 0;
}
typedef struct {int starttls,plain,login,xoauth2,utf8,bit8;} Caps;
static int reply(uintptr_t h,int64_t deadline,Caps* caps) {
    char row[513];
    int first=0;
    for(int i=0;i<64;i++) {
        if(!line(h,row,deadline)||strlen(row)<3||
           row[0]<'2'||row[0]>'5'||row[1]<'0'||row[1]>'9'||row[2]<'0'||row[2]>'9')return -2;
        int code=(row[0]-'0')*100+(row[1]-'0')*10+row[2]-'0';
        if(first&&code!=first)return -2;
        first=code;
        if(!row[3])return code;
        if(row[3]!=' '&&row[3]!='-')return -2;
        if(caps&&i>0&&code==250) {
            const char* p=row+4;
            if(!strcasecmp(p,"STARTTLS"))caps->starttls=1;
            if(!strcasecmp(p,"SMTPUTF8"))caps->utf8=1;
            if(!strcasecmp(p,"8BITMIME"))caps->bit8=1;
            if(!strncasecmp(p,"AUTH ",5)) {
                p+=5;
                while(*p) {
                    while(*p==' ')p++;
                    size_t n=strcspn(p," ");
                    if(n==5&&!strncasecmp(p,"PLAIN",5))caps->plain=1;
                    if(n==5&&!strncasecmp(p,"LOGIN",5))caps->login=1;
                    if(n==7&&!strncasecmp(p,"XOAUTH2",7))caps->xoauth2=1;
                    p+=n;
                }
            }
        }
        if(row[3]==' ')return code;
    }
    return -2;
}
static int command(uintptr_t h,const char* s,int timeout,Caps* caps) {
    int64_t deadline=ms()+timeout;
    if(!sendall(h,(const uint8_t*)s,strlen(s),deadline))return -2;
    return reply(h,deadline,caps);
}
static int rejected(int code) {return code>=400&&code<=599?code:-2;}
int noemailerSmtpValidateMessage(const uint8_t* p,size_t n) {
    if(!p||!n||n>LIMIT||!noemailerSmtpUtf8(p,n)||n<2||p[n-2]!='\r'||p[n-1]!='\n')return 0;
    size_t count=0;int separator=0;
    for(size_t i=0;i<n;i++) {
        if(p[i]=='\r') {
            if(i+1>=n||p[++i]!='\n')return 0;
            if(!count)separator=1;
            count=0;
        } else {
            if(p[i]=='\n'||p[i]==0||(++count)>998)return 0;
        }
    }
    return separator;
}
int noemailerSmtpNativeVersion(void){return 1;}
typedef struct {uintptr_t handle;Caps caps;unsigned uses;int64_t last;} Connection;
struct NoemailerSmtpPool {
    pthread_mutex_t lock;
    char host[254];
    uint8_t user[151],secret[3073];
    size_t un,pn;
    unsigned port,capacity,max_messages;
    int timeout,mode,auth;
    Connection connections[16];
};
static void drop(Connection* c,int polite,int timeout) {
    if(c->handle){
        if(polite)(void)command(c->handle,"QUIT\r\n",timeout,0);
        noemailerNetClose(c->handle);
    }
    memset(c,0,sizeof *c);
}
/* auth: 0 auto password, 1 PLAIN, 2 LOGIN, 3 XOAUTH2. */
static int encoded_command(uintptr_t h,const char* prefix,const uint8_t* raw,size_t n,int timeout) {
    char out[4600];
    size_t k=strlen(prefix),need=4*((n+2)/3);
    if(k+need+3>sizeof out)return -4;
    memcpy(out,prefix,k);
    int used=EVP_EncodeBlock((uint8_t*)out+k,raw,(int)n);
    if(used<0||(size_t)used!=need){OPENSSL_cleanse(out,sizeof out);return -4;}
    memcpy(out+k+need,"\r\n",3);
    int result=command(h,out,timeout,0);
    OPENSSL_cleanse(out,sizeof out);
    return result;
}
static int authenticate(NoemailerSmtpPool* p,Connection* c) {
    if(!p->un)return 235;
    int auth=p->auth?p->auth:(c->caps.plain?1:2);
    uintptr_t h=c->handle;
    int code=-4;
    if(auth==1&&c->caps.plain) {
        uint8_t raw[302];
        raw[0]=0;memcpy(raw+1,p->user,p->un);raw[1+p->un]=0;memcpy(raw+2+p->un,p->secret,p->pn);
        code=encoded_command(h,"AUTH PLAIN ",raw,p->un+p->pn+2,p->timeout);
        OPENSSL_cleanse(raw,sizeof raw);
    } else if(auth==2&&c->caps.login) {
        code=command(h,"AUTH LOGIN\r\n",p->timeout,0);
        if(code==334)code=encoded_command(h,"",p->user,p->un,p->timeout);
        if(code==334)code=encoded_command(h,"",p->secret,p->pn,p->timeout);
    } else if(auth==3&&c->caps.xoauth2) {
        uint8_t raw[3300];
        int n=snprintf((char*)raw,sizeof raw,"user=%.*s\001auth=Bearer %.*s\001\001",(int)p->un,p->user,(int)p->pn,p->secret);
        if(n>0&&(size_t)n<sizeof raw)code=encoded_command(h,"AUTH XOAUTH2 ",raw,(size_t)n,p->timeout);
        OPENSSL_cleanse(raw,sizeof raw);
        if(code==334)code=command(h,"\r\n",p->timeout,0);
    }
    return code;
}
static int connect_pool(NoemailerSmtpPool* p,Connection* c) {
    size_t hn=strlen(p->host);
    intptr_t s=noemailerNetConnect((const uint8_t*)p->host,hn,p->port,p->timeout);
    if(s<0)return -2;
    c->handle=(uintptr_t)s;
    uintptr_t h=c->handle;
    int code;
    if(p->mode==1&&(!noemailerNetStartTLS(h,(const uint8_t*)p->host,hn)||!noemailerNetVerified(h)))return -4;
    code=reply(h,ms()+p->timeout,0);
    if(code!=220)return rejected(code);
    code=command(h,"EHLO localhost\r\n",p->timeout,&c->caps);
    if(code!=250)return rejected(code);
    if(p->mode==0) {
        if(!c->caps.starttls||command(h,"STARTTLS\r\n",p->timeout,0)!=220||
           !noemailerNetStartTLS(h,(const uint8_t*)p->host,hn)||!noemailerNetVerified(h))return -4;
        memset(&c->caps,0,sizeof c->caps);
        code=command(h,"EHLO localhost\r\n",p->timeout,&c->caps);
        if(code!=250)return rejected(code);
    }
    code=authenticate(p,c);
    return code==235?250:code>=400&&code<=599?code:-4;
}
NoemailerSmtpPool* noemailerSmtpPoolOpen(const uint8_t* host,size_t hn,unsigned port,int timeout,int mode,
    const uint8_t* user,size_t un,const uint8_t* secret,size_t pn,int auth,unsigned capacity,unsigned max_messages) {
    if(!host||!hn||hn>253||memchr(host,0,hn)||!port||port>65535||timeout<100||timeout>300000||
       (mode!=0&&mode!=1)||auth<0||auth>3||un>150||pn>(auth==3?3072u:150u)|| (!!un!=!!pn)||
       (un&&(!user||!secret||memchr(user,0,un)||memchr(secret,0,pn)))||
       !capacity||capacity>16||!max_messages||max_messages>1000)return NULL;
    if(auth==3){
        if(!un)return NULL;
        for(size_t i=0;i<un;i++)if(user[i]<33||user[i]>126||user[i]=='=')return NULL;
        for(size_t i=0;i<pn;i++)if(secret[i]<33||secret[i]>126)return NULL;
    }
    NoemailerSmtpPool* p=calloc(1,sizeof *p);
    if(!p)return NULL;
    if(pthread_mutex_init(&p->lock,NULL)){free(p);return NULL;}
    memcpy(p->host,host,hn);
    if(un){memcpy(p->user,user,un);memcpy(p->secret,secret,pn);}
    p->un=un;p->pn=pn;p->port=port;p->timeout=timeout;p->mode=mode;p->auth=auth;p->capacity=capacity;p->max_messages=max_messages;
    return p;
}
static int deliver(Connection* c,int timeout,const uint8_t* from,size_t fn,const uint8_t* to,size_t tn,const uint8_t* mime,size_t mn) {
    uintptr_t h=c->handle;
    int result=-2,code;
    char buf[513];
    int bit8=noemailerSmtpHas8bit(mime,mn),utf8=bit8||noemailerSmtpHas8bit(from,fn)||noemailerSmtpHas8bit(to,tn);
    if((utf8&&!c->caps.utf8)||(bit8&&!c->caps.bit8))return 556;
    snprintf(buf,sizeof buf,"MAIL FROM:<%.*s>%s%s\r\n",(int)fn,(const char*)from,utf8?" SMTPUTF8":"",bit8?" BODY=8BITMIME":"");
    code=command(h,buf,timeout,0);
    if(code!=250){result=rejected(code);goto done;}
    snprintf(buf,sizeof buf,"RCPT TO:<%.*s>\r\n",(int)tn,(const char*)to);
    code=command(h,buf,timeout,0);
    if(code!=250&&code!=251&&code!=252){result=rejected(code);goto done;}
    code=command(h,"DATA\r\n",timeout,0);
    if(code!=354){result=rejected(code);goto done;}
    int64_t deadline=ms()+timeout;
    for(size_t offset=0;offset<mn;) {
        size_t end=offset;
        while(end<mn&&mime[end]!='\r')end++;
        end+=2;
        if(mime[offset]=='.'&&!sendall(h,(const uint8_t*)".",1,deadline))goto done;
        if(!sendall(h,mime+offset,end-offset,deadline))goto done;
        offset=end;
    }
    result=-3;
    if(!sendall(h,(const uint8_t*)".\r\n",3,deadline))goto done;
    code=reply(h,ms()+timeout,0);
    if(code==250|| (code>=400&&code<=599))result=code;
done:
    return result;
}
int noemailerSmtpPoolSend(NoemailerSmtpPool* p,const uint8_t* from,size_t fn,const uint8_t* to,size_t tn,const uint8_t* mime,size_t mn) {
    if(!p||!noemailerSmtpMailbox(from,fn,0)||!noemailerSmtpMailbox(to,tn,0)||!noemailerSmtpValidateMessage(mime,mn))return -1;
    /* A connection is exclusively leased to one caller. No network I/O under the pool mutex. */
    pthread_mutex_lock(&p->lock);
    unsigned slot=p->capacity;
    for(unsigned i=0;i<p->capacity;i++)if(p->connections[i].uses!=UINT_MAX&&p->connections[i].handle){slot=i;break;}
    if(slot==p->capacity)for(unsigned i=0;i<p->capacity;i++)if(p->connections[i].uses!=UINT_MAX){slot=i;break;}
    if(slot==p->capacity){pthread_mutex_unlock(&p->lock);return -5;}
    Connection c=p->connections[slot];
    p->connections[slot]=(Connection){.uses=UINT_MAX};
    pthread_mutex_unlock(&p->lock);
    if(c.handle&&(ms()-c.last>60000||command(c.handle,"NOOP\r\n",p->timeout,0)!=250))drop(&c,0,p->timeout);
    int result=c.handle?250:connect_pool(p,&c);
    if(result==250)result=deliver(&c,p->timeout,from,fn,to,tn,mime,mn);
    /* Only acknowledged DATA transactions return a reusable session. */
    if(result!=250)drop(&c,0,p->timeout);
    else if(++c.uses>=p->max_messages)drop(&c,1,p->timeout);
    else c.last=ms();
    pthread_mutex_lock(&p->lock);
    p->connections[slot]=c;
    pthread_mutex_unlock(&p->lock);
    return result;
}
/* Owner must stop and join callers before close. */
void noemailerSmtpPoolClose(NoemailerSmtpPool* p) {
    if(!p)return;
    for(unsigned i=0;i<p->capacity;i++)drop(&p->connections[i],1,p->timeout);
    pthread_mutex_destroy(&p->lock);
    OPENSSL_cleanse(p,sizeof *p);free(p);
}
int noemailerSmtpSubmit(const uint8_t* host,size_t hn,unsigned port,int timeout,int mode,
    const uint8_t* user,size_t un,const uint8_t* password,size_t pn,
    const uint8_t* from,size_t fn,const uint8_t* to,size_t tn,const uint8_t* mime,size_t mn) {
    NoemailerSmtpPool* p=noemailerSmtpPoolOpen(host,hn,port,timeout,mode,user,un,password,pn,0,1,1);
    if(!p)return -1;
    int result=noemailerSmtpPoolSend(p,from,fn,to,tn,mime,mn);
    noemailerSmtpPoolClose(p);
    return result;
}

uintptr_t noemailerSmtpPoolOpenABI(const uint8_t* host,size_t hn,unsigned port,int timeout,int mode,
    const uint8_t* user,size_t un,const uint8_t* secret,size_t pn,int auth,unsigned capacity,unsigned max_messages) {
    return (uintptr_t)noemailerSmtpPoolOpen(host,hn,port,timeout,mode,user,un,secret,pn,auth,capacity,max_messages);
}
int noemailerSmtpPoolSendABI(uintptr_t p,const uint8_t* from,size_t fn,const uint8_t* to,size_t tn,const uint8_t* mime,size_t mn) {
    return noemailerSmtpPoolSend((NoemailerSmtpPool*)p,from,fn,to,tn,mime,mn);
}
void noemailerSmtpPoolCloseABI(uintptr_t p){noemailerSmtpPoolClose((NoemailerSmtpPool*)p);}
