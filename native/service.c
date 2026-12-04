/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <signal.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>
#include <sys/stat.h>
#include <openssl/evp.h>
#include <openssl/crypto.h>
#include <sqlite3.h>
#define MAX_MESSAGE (25u*1024u*1024u)
extern intptr_t noemailerNetConnect(const unsigned char*,size_t,unsigned,int);
extern int noemailerNetStartTLS(uintptr_t,const unsigned char*,size_t);
extern ptrdiff_t noemailerNetRead(uintptr_t,unsigned char*,size_t);
extern ptrdiff_t noemailerNetWrite(uintptr_t,unsigned char*,size_t);
extern int noemailerNetVerified(uintptr_t);
extern int noemailerNetClose(uintptr_t);
extern intptr_t noemailerQueueOpen(const unsigned char*,size_t);
extern int noemailerQueueClose(uintptr_t);
extern int noemailerQueueEnqueue(uintptr_t,const unsigned char*,size_t,const unsigned char*,size_t,const unsigned char*,size_t,unsigned char*);
extern int noemailerQueueClaim(uintptr_t,unsigned char*,unsigned char*,unsigned char*,size_t,unsigned char*,size_t,unsigned char*,size_t,size_t*);
extern int noemailerQueueFinish(uintptr_t,const unsigned char*,const unsigned char*,int,int,int);
extern int noemailerQueueRecover(uintptr_t);
extern ptrdiff_t noemailerDkimSign(const unsigned char*,size_t,const unsigned char*,size_t,const unsigned char*,size_t,const unsigned char*,size_t,unsigned char*,size_t);
#ifndef NOEMAILER_SQLITE_ONLY
extern intptr_t noemailerPgOpen(const char*);
extern int noemailerPgClose(uintptr_t);
extern int noemailerPgEnqueue(uintptr_t,const unsigned char*,size_t,const unsigned char*,size_t,const unsigned char*,size_t,unsigned char*);
extern int noemailerPgClaim(uintptr_t,unsigned char*,unsigned char*,unsigned char*,size_t,unsigned char*,size_t,unsigned char*,size_t,size_t*);
extern int noemailerPgFinish(uintptr_t,const unsigned char*,const unsigned char*,int,int,int);
extern int noemailerPgRecover(uintptr_t);
extern int noemailerPgStatus(uintptr_t,int[5]);
extern intptr_t noemailerNoeOpen(const char*);
extern int noemailerNoeClose(uintptr_t);
extern int noemailerNoeEnqueue(uintptr_t,const unsigned char*,size_t,const unsigned char*,size_t,const unsigned char*,size_t,unsigned char*);
extern int noemailerNoeClaim(uintptr_t,unsigned char*,unsigned char*,unsigned char*,size_t,unsigned char*,size_t,unsigned char*,size_t,size_t*);
extern int noemailerNoeFinish(uintptr_t,const unsigned char*,const unsigned char*,int,int,int);
extern int noemailerNoeRecover(uintptr_t);
extern int noemailerNoeStatus(uintptr_t,int[5]);
#endif
#ifdef NOEMAILER_SQLITE_ONLY
static intptr_t openq(const char *path);
#define qclose noemailerQueueClose
#define qenq noemailerQueueEnqueue
#define qclaim noemailerQueueClaim
#define qfinish noemailerQueueFinish
#define qrecover noemailerQueueRecover
#else
static int pg_mode, noe_mode;
static intptr_t openq(const char *path);
static int qclose(uintptr_t h){return noe_mode?noemailerNoeClose(h):pg_mode?noemailerPgClose(h):noemailerQueueClose(h);}
static int qenq(uintptr_t h,const unsigned char*a,size_t an,const unsigned char*b,size_t bn,const unsigned char*m,size_t mn,unsigned char*id){return noe_mode?noemailerNoeEnqueue(h,a,an,b,bn,m,mn,id):pg_mode?noemailerPgEnqueue(h,a,an,b,bn,m,mn,id):noemailerQueueEnqueue(h,a,an,b,bn,m,mn,id);}
static int qclaim(uintptr_t h,unsigned char*j,unsigned char*t,unsigned char*a,size_t ac,unsigned char*b,size_t bc,unsigned char*m,size_t mc,size_t*l){return noe_mode?noemailerNoeClaim(h,j,t,a,ac,b,bc,m,mc,l):pg_mode?noemailerPgClaim(h,j,t,a,ac,b,bc,m,mc,l):noemailerQueueClaim(h,j,t,a,ac,b,bc,m,mc,l);}
static int qfinish(uintptr_t h,const unsigned char*j,const unsigned char*t,int s,int c,int d){return noe_mode?noemailerNoeFinish(h,j,t,s,c,d):pg_mode?noemailerPgFinish(h,j,t,s,c,d):noemailerQueueFinish(h,j,t,s,c,d);}
static int qrecover(uintptr_t h){return noe_mode?noemailerNoeRecover(h):pg_mode?noemailerPgRecover(h):noemailerQueueRecover(h);}
#endif
static int argc_; static char **argv_; static int called, service_status=1;
static volatile sig_atomic_t stopping;
static atomic_int failed;
static void stop(int sig){(void)sig;stopping=1;}
static int mailbox(const unsigned char *p,size_t n){
 if(!p||n<5||n>254)return 0;
 size_t at=0,label=0;int dot=0;
 while(at<n&&p[at]!='@'){
  unsigned c=p[at];if(!(isalnum(c)||strchr(".!#$%&'*+-/=?^_`{|}~",(int)c))||c==0||c>=128||(c=='.'&&(at==0||p[at-1]=='.')))return 0;at++;
 }
 if(!at||at>64||at>=n-3||p[at-1]=='.')return 0;
 for(size_t i=at+1;i<n;i++){unsigned c=p[i];if(c=='.'){if(!label||p[i-1]=='-')return 0;label=0;dot=1;}else{if(c>=128||(!isalnum(c)&&c!='-')||(!label&&c=='-')||++label>63)return 0;}}
 return dot&&label&&p[n-1]!='-';
}
static int wire(const unsigned char *p,size_t n){
 if(!p||n<4||n>MAX_MESSAGE||p[n-2]!=13||p[n-1]!=10)return 0;
 size_t col=0;int separator=0,headers=1;
 for(size_t i=0;i<n;i++){
  unsigned c=p[i];if(c==13){if(i+1>=n||p[i+1]!=10)return 0;
   if(headers&&col==0){separator=1;headers=0;}
   col=0;i++;continue;}
  if(c==10||c==0||c>126||(c<32&&c!=9)||++col>998)return 0;
  if(headers&&col==1&&n-i>=4&&!strncasecmp((const char*)p+i,"Bcc:",4))return 0;
 }
 return separator;
}
int noemailerNativeMailbox(const char *s){return s&&mailbox((const unsigned char*)s,strlen(s));}
int noemailerNativeWire(const unsigned char *p,size_t n){return wire(p,n);}
extern int noemailerMcpRun(int,char**,volatile sig_atomic_t*);
static int write_all(uintptr_t h,const void *p,size_t n){size_t off=0;while(off<n){ptrdiff_t k=noemailerNetWrite(h,(unsigned char*)p+off,n-off);if(k<=0||(size_t)k>n-off)return 0;off+=(size_t)k;}return 1;}
static int command(uintptr_t h,const char *s){return write_all(h,s,strlen(s));}
typedef struct {unsigned char buf[4096];size_t pos,end;} ReplyReader;
static int reply_byte(uintptr_t h,ReplyReader*r,unsigned char*c){
 if(r->pos==r->end){ptrdiff_t n=noemailerNetRead(h,r->buf,sizeof r->buf);if(n<=0||(size_t)n>sizeof r->buf)return 0;r->pos=0;r->end=(size_t)n;}
 *c=r->buf[r->pos++];return 1;
}
static int reply(uintptr_t h,ReplyReader*r,int *tls,int *auth){
 int first=0;for(int i=0;i<64;i++){char line[513];size_t n=0;
  for(;;){unsigned char c;if(!reply_byte(h,r,&c))return -1;if(c==13){if(!reply_byte(h,r,&c)||c!=10)return -1;break;}if(c==10||c==0||n>=510)return -1;line[n++]=(char)c;}
  line[n]=0;if(n<3||!isdigit((unsigned char)line[0])||!isdigit((unsigned char)line[1])||!isdigit((unsigned char)line[2]))return -1;
  int code=(line[0]-'0')*100+(line[1]-'0')*10+line[2]-'0';if(!i)first=code;if(code!=first)return -1;
  if(n>3){if(line[3]!=' '&&line[3]!='-')return -1;if(i&&tls&&!strcasecmp(line+4,"STARTTLS"))*tls=1;
   if(i&&auth&&!strncasecmp(line+4,"AUTH ",5)){char *save=NULL;for(char *t=strtok_r(line+9," ",&save);t;t=strtok_r(NULL," ",&save))if(!strcasecmp(t,"PLAIN"))*auth=1;}}
  if(n==3||line[3]==' ')return code;
 }return -1;
}
typedef struct {const char *host,*user,*password;unsigned port;int implicit;} Config;
static int disposition(int code){return code>=500&&code<600?3:0;}
static int deliver(const Config *c,const unsigned char *from,size_t fn,const unsigned char *to,size_t tn,const unsigned char *raw,size_t n,int *code){
 *code=-1;if(!mailbox(from,fn)||!mailbox(to,tn)||!wire(raw,n))return 3;
 intptr_t session=noemailerNetConnect((const unsigned char*)c->host,strlen(c->host),c->port,10000);if(session<0)return 0;
 uintptr_t h=(uintptr_t)session;int state=0,tls=0,auth=0;ReplyReader reader={0};
 if(c->implicit&&(!noemailerNetStartTLS(h,(const unsigned char*)c->host,strlen(c->host))||!noemailerNetVerified(h)))goto done;
 *code=reply(h,&reader,NULL,NULL);if(*code!=220)goto reject;
 if(!command(h,"EHLO localhost\r\n"))goto done;
 *code=reply(h,&reader,&tls,&auth);if(*code!=250)goto reject;
 if(!c->implicit){if(!tls){state=3;goto done;}if(!command(h,"STARTTLS\r\n"))goto done;*code=reply(h,&reader,NULL,NULL);if(*code!=220)goto reject;
  if(reader.pos!=reader.end)goto done; /* Never carry plaintext into TLS. */
  if(!noemailerNetStartTLS(h,(const unsigned char*)c->host,strlen(c->host))||!noemailerNetVerified(h))goto done;
  auth=0;if(!command(h,"EHLO localhost\r\n"))goto done;*code=reply(h,&reader,NULL,&auth);if(*code!=250)goto reject;}
 if(c->user){unsigned char secret[512]={0},encoded[685];char line[720];size_t u=strlen(c->user),p=strlen(c->password);
  if(!auth||u+p+2>sizeof secret){state=3;goto done;}memcpy(secret+1,c->user,u);memcpy(secret+u+2,c->password,p);int k=EVP_EncodeBlock(encoded,secret,(int)(u+p+2));
  int z=snprintf(line,sizeof line,"AUTH PLAIN %.*s\r\n",k,encoded);OPENSSL_cleanse(secret,sizeof secret);OPENSSL_cleanse(encoded,sizeof encoded);
  int ok=z>0&&z<(int)sizeof line&&write_all(h,line,(size_t)z);OPENSSL_cleanse(line,sizeof line);if(!ok)goto done;
  *code=reply(h,&reader,NULL,NULL);if(*code!=235)goto reject;}
 char line[300];snprintf(line,sizeof line,"MAIL FROM:<%.*s>\r\n",(int)fn,from);if(!command(h,line))goto done;*code=reply(h,&reader,NULL,NULL);if(*code!=250)goto reject;
 snprintf(line,sizeof line,"RCPT TO:<%.*s>\r\n",(int)tn,to);if(!command(h,line))goto done;*code=reply(h,&reader,NULL,NULL);if(*code!=250&&*code!=251&&*code!=252)goto reject;
 if(!command(h,"DATA\r\n"))goto done;
 *code=reply(h,&reader,NULL,NULL);if(*code!=354)goto reject;
 /* Preserve the signed bytes, adding SMTP transparency only on the wire. */
 unsigned char chunk[16384];size_t used=0;
 for(size_t off=0;off<n;){
  size_t end=off;while(end<n&&raw[end]!=10)end++;
  if(end==n)goto done;
  size_t len=end-off+1,extra=raw[off]=='.';
  if(len+extra>sizeof chunk)goto done;
  if(used+len+extra>sizeof chunk){if(!write_all(h,chunk,used))goto done;used=0;}
  if(extra)chunk[used++]='.';
  memcpy(chunk+used,raw+off,len);used+=len;off=end+1;
 }
 if(used&&!write_all(h,chunk,used))goto done;
 state=4; /* The terminator may be accepted even if its reply is lost. */
 if(!command(h,".\r\n"))goto done;
 *code=reply(h,&reader,NULL,NULL);if(*code==250)state=2;else if(*code>=400&&*code<600)state=disposition(*code);
 if(state==2)command(h,"QUIT\r\n");
 goto done;
reject:state=disposition(*code);
done:noemailerNetClose(h);return state;
}
static intptr_t openq(const char *path){
#ifndef NOEMAILER_SQLITE_ONLY
 if(noe_mode)return noemailerNoeOpen(path);
 if(pg_mode)return noemailerPgOpen(getenv("NOEMAILER_PG_DSN"));
#endif
 return noemailerQueueOpen((const unsigned char*)path,strlen(path));
}
static unsigned char *read_input(FILE *f,size_t cap,size_t *n){unsigned char *p=malloc(cap+1);if(!p)return NULL;*n=fread(p,1,cap+1,f);if(ferror(f)||*n>cap){free(p);return NULL;}return p;}
static int enqueue(const char *db,const char *sender,const char *to){
 size_t n=0;unsigned char *raw=read_input(stdin,MAX_MESSAGE,&n);if(!raw||!mailbox((const unsigned char*)sender,strlen(sender))||!mailbox((const unsigned char*)to,strlen(to))||!wire(raw,n)){free(raw);return 1;}
 const char *d=getenv("NOEMAILER_DKIM_DOMAIN"),*s=getenv("NOEMAILER_DKIM_SELECTOR"),*k=getenv("NOEMAILER_DKIM_KEY_FILE");
 if(d||s||k){if(!d||!s||!k){free(raw);return 1;}FILE *key=fopen(k,"rb");size_t pn=0;unsigned char *pem=key?read_input(key,65536,&pn):NULL;if(key)fclose(key);unsigned char *out=malloc(n+2048);ptrdiff_t m=pem&&out?noemailerDkimSign(raw,n,(const unsigned char*)d,strlen(d),(const unsigned char*)s,strlen(s),pem,pn,out,n+2048):-1;if(pem){OPENSSL_cleanse(pem,pn);free(pem);}free(raw);raw=out;if(m<=0||!wire(raw,(size_t)m)){free(raw);return 1;}n=(size_t)m;}
 intptr_t h=openq(db);unsigned char id[32];int ok=h>=0&&qenq((uintptr_t)h,(const unsigned char*)sender,strlen(sender),(const unsigned char*)to,strlen(to),raw,n,id)==1;if(h>=0)qclose((uintptr_t)h);free(raw);if(ok)printf("%.*s\n",32,id);return ok?0:1;
}
typedef struct {const char *path;Config config;} Worker;
static void *worker(void *arg){Worker *w=arg;intptr_t h=openq(w->path);unsigned char *raw=malloc(MAX_MESSAGE);if(h<0||!raw){atomic_store(&failed,1);if(h>=0)qclose((uintptr_t)h);free(raw);return NULL;}
 while(!stopping&&!atomic_load(&failed)){unsigned char job[32],token[32],from[254],to[254];size_t lens[4];int r=qclaim((uintptr_t)h,job,token,from,sizeof from,to,sizeof to,raw,MAX_MESSAGE,lens);if(r<0){atomic_store(&failed,1);break;}if(!r){struct timespec t={0,250000000};nanosleep(&t,NULL);continue;}
  int code,state=deliver(&w->config,from,lens[0],to,lens[1],raw,lens[2],&code);int delay=15;for(size_t i=1;i<lens[3]&&delay<3600;i++)delay*=2;if(delay>3600)delay=3600;if(qfinish((uintptr_t)h,job,token,state,code,delay)!=1){atomic_store(&failed,1);break;}}
 qclose((uintptr_t)h);free(raw);return NULL;
}
static int status(const char *path){
#ifndef NOEMAILER_SQLITE_ONLY
 if(pg_mode||noe_mode){intptr_t h=openq(path);int counts[5];if(h<0)return 1;int good=noe_mode?noemailerNoeStatus((uintptr_t)h,counts):noemailerPgStatus((uintptr_t)h,counts);qclose((uintptr_t)h);if(!good)return 1;const char*names[]={"pending","sending","sent","dead","uncertain"};for(int i=0;i<5;i++)printf("%s %d\n",names[i],counts[i]);return 0;}
#endif
 sqlite3 *db=NULL;sqlite3_stmt *s=NULL;int rc=1;if(sqlite3_open_v2(path,&db,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK)goto done;
 if(sqlite3_prepare_v2(db,"SELECT state,count(*) FROM native_mail_jobs GROUP BY state ORDER BY state",-1,&s,NULL)!=SQLITE_OK)goto done;
 const char *names[]={"pending","sending","sent","dead","uncertain"};int counts[5]={0},step;while((step=sqlite3_step(s))==SQLITE_ROW){int x=sqlite3_column_int(s,0);if(x<0||x>4)goto done;counts[x]=sqlite3_column_int(s,1);}if(step!=SQLITE_DONE)goto done;
 for(int i=0;i<5;i++)printf("%s %d\n",names[i],counts[i]);
 rc=0;
done:sqlite3_finalize(s);sqlite3_close(db);return rc;}
static int number(const char *s,int min,int max){char *e=NULL;long n=strtol(s,&e,10);return e&&*e==0&&n>=min&&n<=max?(int)n:-1;}
extern int noemailerInboundRun(const char*,const char*,const char*,const char*,const char*,const char*,int,int);
extern int noemailerAuthAvailable(void);
static int run(void){
 if(argc_>=2&&(!strcmp(argv_[1],"mcp-stdio")||!strcmp(argv_[1],"mcp-http")||!strcmp(argv_[1],"mcp-operator")))return noemailerMcpRun(argc_,argv_,&stopping);
 if(argc_==9&&!strcmp(argv_[1],"inbound")){
  int submission=!strcmp(argv_[8],"submission");if(!submission&&strcmp(argv_[8],"mx"))return 2;
  int auth=getenv("NOEMAILER_CHECK_AUTH")&&strcmp(getenv("NOEMAILER_CHECK_AUTH"),"0");
  if(auth&&!noemailerAuthAvailable()){fprintf(stderr,"native mail-auth provider unavailable\n");return 2;}
  return noemailerInboundRun(argv_[2],argv_[3],argv_[4],argv_[5],argv_[6],argv_[7],submission,auth);
 }
 const char*backend=getenv("NOEMAILER_QUEUE_BACKEND");if(backend&&strcmp(backend,"sqlite")){
#ifdef NOEMAILER_SQLITE_ONLY
  fprintf(stderr,"queue backend unavailable in SQLite-only build\n");return 2;
#else
  if(!strcmp(backend,"postgresql"))pg_mode=1;else if(!strcmp(backend,"noesql"))noe_mode=1;else{fprintf(stderr,"unsupported native queue backend\n");return 2;}
#endif
 }
 if(argc_==5&&!strcmp(argv_[1],"enqueue"))return enqueue(argv_[2],argv_[3],argv_[4]);
 if(argc_==3&&!strcmp(argv_[1],"status"))return status(argv_[2]);
 if(argc_==4&&!strcmp(argv_[1],"recover")&&!strcmp(argv_[3],"ALL-WORKERS-STOPPED")){intptr_t h=openq(argv_[2]);if(h<0)return 1;int r=qrecover((uintptr_t)h);qclose((uintptr_t)h);if(r>=0)printf("%d\n",r);return r<0;}
 if(argc_==7&&!strcmp(argv_[1],"worker")){
  int port=number(argv_[4],1,65535),n=number(argv_[6],1,16),implicit=!strcmp(argv_[5],"implicit");if(port<0||n<0||(!implicit&&strcmp(argv_[5],"starttls")))return 2;
  const char *u=getenv("SMTP_USER"),*p=getenv("SMTP_PASSWORD");if((u&&*u)!=(p&&*p))return 2;if(u&&!*u)u=NULL;
  Worker w={argv_[2],{argv_[3],u,p,(unsigned)port,implicit}};pthread_t threads[16];int i=0;for(;i<n;i++)if(pthread_create(&threads[i],NULL,worker,&w)){atomic_store(&failed,1);break;}for(int j=0;j<i;j++)pthread_join(threads[j],NULL);return atomic_load(&failed)?1:0;}
 fprintf(stderr,"usage: noemailer enqueue DB FROM TO < message.eml | status DB | worker DB HOST PORT starttls|implicit WORKERS(1-16) | recover DB ALL-WORKERS-STOPPED | mcp-stdio DB | mcp-http DB PORT | mcp-operator DB review|approve|reject ID [DIGEST]\n");return 2;
}
int noemailerServiceRun(void){called=1;service_status=run();return service_status;}
#ifndef NOEMAILER_STANDALONE
extern int64_t noqeri_entry(void*);
#endif
int main(int argc,char **argv){argc_=argc;argv_=argv;umask(077);signal(SIGPIPE,SIG_IGN);signal(SIGINT,stop);signal(SIGTERM,stop);
#ifdef NOEMAILER_STANDALONE
 return noemailerServiceRun();
#else
 noqeri_entry(NULL);return called?service_status:1;
#endif
}
