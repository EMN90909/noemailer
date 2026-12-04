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
int noemailerSmtpMailbox(const uint8_t* p,size_t n,int allow_empty) {
    if(!n) return allow_empty;
    if(!p||n>254) return 0;
    size_t at=0;
    while(at<n&&p[at]!='@') {
        unsigned char c=p[at];
        if(!alnum(c)&&!strchr("!#$%&'*+-/=?^_\x60{|}~.",c))return 0;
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
typedef struct {int starttls,plain;} Caps;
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
            if(!strncasecmp(p,"AUTH ",5)) {
                p+=5;
                while(*p) {
                    while(*p==' ')p++;
                    size_t n=strcspn(p," ");
                    if(n==5&&!strncasecmp(p,"PLAIN",5))caps->plain=1;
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
    if(!p||!n||n>LIMIT||n<2||p[n-2]!='\r'||p[n-1]!='\n')return 0;
    size_t count=0;int separator=0;
    for(size_t i=0;i<n;i++) {
        if(p[i]=='\r') {
            if(i+1>=n||p[++i]!='\n')return 0;
            if(!count)separator=1;
            count=0;
        } else {
            if(p[i]=='\n'||p[i]==0||p[i]>127||(++count)>998)return 0;
        }
    }
    return separator;
}
int noemailerSmtpNativeVersion(void){return 1;}
int noemailerSmtpSubmit(const uint8_t* host,size_t hn,unsigned port,int timeout,int mode,
    const uint8_t* user,size_t un,const uint8_t* password,size_t pn,
    const uint8_t* from,size_t fn,const uint8_t* to,size_t tn,const uint8_t* mime,size_t mn) {
    if(!host||!hn||hn>253||!port||port>65535||timeout<100||timeout>300000||
       (mode!=0&&mode!=1)||un>150||pn>150|| (!!un!=!!pn)||
       (un&&(!user||!password||memchr(user,0,un)||memchr(password,0,pn)))||
       !noemailerSmtpMailbox(from,fn,0)||!noemailerSmtpMailbox(to,tn,0)||!noemailerSmtpValidateMessage(mime,mn))return -1;
    intptr_t session=noemailerNetConnect(host,hn,port,timeout);
    if(session<0)return -2;
    uintptr_t h=(uintptr_t)session;
    int result=-2,code;
    char buf[513];
    Caps caps={0,0};
    if(mode==1&&(!noemailerNetStartTLS(h,host,hn)||!noemailerNetVerified(h))){result=-4;goto done;}
    code=reply(h,ms()+timeout,0);
    if(code!=220){result=rejected(code);goto done;}
    code=command(h,"EHLO localhost\r\n",timeout,&caps);
    if(code!=250){result=rejected(code);goto done;}
    if(mode==0) {
        if(!caps.starttls||command(h,"STARTTLS\r\n",timeout,0)!=220||
           !noemailerNetStartTLS(h,host,hn)||!noemailerNetVerified(h)){result=-4;goto done;}
        caps=(Caps){0,0};
        code=command(h,"EHLO localhost\r\n",timeout,&caps);
        if(code!=250){result=rejected(code);goto done;}
    }
    if(un) {
        if(!caps.plain){result=-4;goto done;}
        uint8_t raw[302],enc[405];
        raw[0]=0;memcpy(raw+1,user,un);raw[1+un]=0;memcpy(raw+2+un,password,pn);
        int len=EVP_EncodeBlock(enc,raw,(int)(un+pn+2));
        OPENSSL_cleanse(raw,sizeof raw);
        if(len<0||len>=405){OPENSSL_cleanse(enc,sizeof enc);result=-4;goto done;}
        snprintf(buf,sizeof buf,"AUTH PLAIN %s\r\n",enc);
        OPENSSL_cleanse(enc,sizeof enc);
        code=command(h,buf,timeout,0);
        OPENSSL_cleanse(buf,sizeof buf);
        if(code!=235){result=code>=400&&code<=599?code:-4;goto done;}
    }
    snprintf(buf,sizeof buf,"MAIL FROM:<%.*s>\r\n",(int)fn,(const char*)from);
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
    if(result==250)(void)command(h,"QUIT\r\n",timeout,0);
done:
    noemailerNetClose(h);
    return result;
}
