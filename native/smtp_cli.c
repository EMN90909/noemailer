/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#include "smtp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/stat.h>
#define MAX_MIME (25u*1024u*1024u)
extern intptr_t noemailerQueueOpen(const uint8_t*,size_t);
extern int noemailerQueueClose(uintptr_t);
extern int noemailerQueueEnqueue(uintptr_t,const uint8_t*,size_t,const uint8_t*,size_t,const uint8_t*,size_t,uint8_t*);
extern int noemailerQueueClaim(uintptr_t,uint8_t*,uint8_t*,uint8_t*,size_t,uint8_t*,size_t,uint8_t*,size_t,size_t*);
extern int noemailerQueueFinish(uintptr_t,const uint8_t*,const uint8_t*,int,int,int);
extern int noemailerQueueRecover(uintptr_t);
static unsigned portnum(const char* p) {
    if(!p||!*p||strspn(p,"0123456789")!=strlen(p))return 0;
    unsigned long n=strtoul(p,0,10);return n>0&&n<=65535?(unsigned)n:0;
}
static const uint8_t* bytes(const char* p){return (const uint8_t*)p;}
static int mode(const char* p){return !strcmp(p,"starttls")?0:!strcmp(p,"implicit")?1:-1;}
static uint8_t* load(const char* path,size_t* n) {
    FILE* f=fopen(path,"rb");
    if(!f){perror("message");return 0;}
    uint8_t* data=malloc(MAX_MIME+1);
    if(!data){fclose(f);return 0;}
    *n=fread(data,1,MAX_MIME+1,f);
    int bad=ferror(f);fclose(f);
    if(bad||!noemailerSmtpValidateMessage(data,*n)){free(data);fprintf(stderr,"invalid message file\n");return 0;}
    return data;
}
static NoemailerSmtpPool* pool(const char* host,unsigned port,int tls,unsigned count,unsigned messages) {
    const char* user=getenv("NOEMAILER_SMTP_USER"),*pass=getenv("NOEMAILER_SMTP_PASSWORD");
    const char* token=getenv("NOEMAILER_SMTP_ACCESS_TOKEN"),*method=getenv("NOEMAILER_SMTP_AUTH");
    if(!user)user="";
    if(!pass)pass="";
    int auth=0;
    if(token&&*token){if(*pass)return NULL;pass=token;auth=3;}
    if(method&&*method){
        int selected=!strcmp(method,"plain")?1:!strcmp(method,"login")?2:!strcmp(method,"xoauth2")?3:-1;
        if(selected<0||(auth&&selected!=auth)||(selected==3&&auth!=3))return NULL;
        auth=selected;
    }
    return noemailerSmtpPoolOpen(bytes(host),strlen(host),port,30000,tls,bytes(user),strlen(user),bytes(pass),strlen(pass),auth,count,messages);
}
static int submit(const char* host,unsigned port,int tls,const uint8_t* from,size_t fn,const uint8_t* to,size_t tn,const uint8_t* data,size_t n) {
    NoemailerSmtpPool* p=pool(host,port,tls,1,1);
    if(!p)return -1;
    int result=noemailerSmtpPoolSend(p,from,fn,to,tn,data,n);
    noemailerSmtpPoolClose(p);
    return result;
}
static int work(const char* db,const char* host,unsigned port,int tls,unsigned jobs) {
    if(!port||tls<0||!*host||strlen(host)>253)return 2;
    intptr_t q=noemailerQueueOpen(bytes(db),strlen(db));
    if(q<0)return 1;
    uint8_t id[32],token[32],sender[254],recipient[254];
    size_t lengths[4]={0};
    uint8_t* mime=malloc(MAX_MIME);
    if(!mime){noemailerQueueClose((uintptr_t)q);return 1;}
    NoemailerSmtpPool* p=pool(host,port,tls,1,jobs);
    if(!p){free(mime);noemailerQueueClose((uintptr_t)q);return 1;}
    int status=0;
    for(unsigned j=0;j<jobs;j++) {
    int r=noemailerQueueClaim((uintptr_t)q,id,token,sender,sizeof sender,recipient,sizeof recipient,mime,MAX_MIME,lengths);
    if(r==0){puts("queue empty");break;}
    if(r<0){status=1;break;}
    if(r==1) {
        int code=noemailerSmtpPoolSend(p,sender,lengths[0],recipient,lengths[1],mime,lengths[2]);
        int state=3,delay=0;
        if(code==250)state=2;
        else if(code==-3)state=4;
        else if(code==-2||(code>=400&&code<500)){
            state=0;delay=30;
            for(size_t a=1;a<lengths[3]&&delay<3600;a++)delay=delay>1800?3600:delay*2;
        }
        if(noemailerQueueFinish((uintptr_t)q,id,token,state,code,delay)==1){
            printf("job %.*s SMTP result %d, requested state %d\n",32,(const char*)id,code,state);
            if(code!=250){status=code==-3?3:1;break;}
        }else {fprintf(stderr,"queue transition failed; stop workers and reconcile claim\n");status=1;break;}
    }
    }
    noemailerSmtpPoolClose(p);
    free(mime);
    if(!noemailerQueueClose((uintptr_t)q))return 1;
    return status;
}
int main(int argc,char** argv) {
    signal(SIGPIPE,SIG_IGN);
    umask(0077);
#ifdef NOEMAILER_LOOM
    extern int64_t noqeri_entry(void*);
    if(argc==2&&!strcmp(argv[1],"abi-check"))return (int)noqeri_entry(NULL);
#endif
    if(argc==8&&!strcmp(argv[1],"send")) {
        size_t n=0;
        uint8_t* data=load(argv[7],&n);
        if(!data)return 1;
        int result=submit(argv[2],portnum(argv[3]),mode(argv[4]),bytes(argv[5]),strlen(argv[5]),bytes(argv[6]),strlen(argv[6]),data,n);
        free(data);
        printf("SMTP result: %d\n",result);
        return result==250?0:result==-3?3:1;
    }
    if(argc==8&&!strcmp(argv[1],"serve")&&mode(argv[7])>=0)
        return noemailerSmtpServe(portnum(argv[2]),argv[3],argv[4],argv[5],argv[6],mode(argv[7]),8);
    if(argc==6&&!strcmp(argv[1],"enqueue")) {
        if(!noemailerSmtpMailbox(bytes(argv[3]),strlen(argv[3]),0)||!noemailerSmtpMailbox(bytes(argv[4]),strlen(argv[4]),0))return 2;
        size_t n=0;uint8_t* data=load(argv[5],&n),id[32];
        if(!data)return 1;
        intptr_t q=noemailerQueueOpen(bytes(argv[2]),strlen(argv[2]));
        if(q<0){free(data);return 1;}
        int rc=noemailerQueueEnqueue((uintptr_t)q,bytes(argv[3]),strlen(argv[3]),bytes(argv[4]),strlen(argv[4]),data,n,id);
        free(data);
        int closed=noemailerQueueClose((uintptr_t)q);
        if(rc==1&&closed){printf("queued %.*s\n",32,(const char*)id);return 0;}
        return 1;
    }
    if(argc==6&&!strcmp(argv[1],"work"))
        return work(argv[2],argv[3],portnum(argv[4]),mode(argv[5]),1);
    if(argc==7&&!strcmp(argv[1],"work-pool")){
        unsigned count=portnum(argv[6]);
        if(!count||count>1000)return 2;
        return work(argv[2],argv[3],portnum(argv[4]),mode(argv[5]),count);
    }
    if(argc==9&&!strcmp(argv[1],"serve-mx")&&!strcmp(argv[8],"--public"))
        return noemailerSmtpServeMX(portnum(argv[2]),argv[3],argv[4],argv[5],argv[6],argv[7],8);
    if(argc==4&&!strcmp(argv[1],"recover")&&!strcmp(argv[3],"--all-workers-stopped")) {
        intptr_t q=noemailerQueueOpen(bytes(argv[2]),strlen(argv[2]));
        if(q<0)return 1;
        int rc=noemailerQueueRecover((uintptr_t)q);
        int closed=noemailerQueueClose((uintptr_t)q);
        if(rc>=0&&closed){printf("quarantined %d interrupted claims\n",rc);return 0;}
        return 1;
    }
    fprintf(stderr,"Usage:\n  noemailer-smtp send HOST PORT starttls|implicit FROM TO MESSAGE.eml\n  noemailer-smtp serve PORT LOCAL_RECIPIENT INBOX.db CERT.pem KEY.pem starttls|implicit\n  noemailer-smtp enqueue QUEUE.db FROM TO MESSAGE.eml\n  noemailer-smtp work QUEUE.db HOST PORT starttls|implicit\n  noemailer-smtp work-pool QUEUE.db HOST PORT starttls|implicit MAX_JOBS\n  noemailer-smtp serve-mx PORT HOSTNAME LOCAL_RECIPIENT INBOX.db CERT.pem KEY.pem --public\n  noemailer-smtp recover QUEUE.db --all-workers-stopped\n");
    return 2;
}
