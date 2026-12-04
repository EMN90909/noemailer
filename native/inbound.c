/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include <openssl/ssl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <sqlite3.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <poll.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <stdint.h>
#define MAX_RAW (2u*1024u*1024u)
#define MAX_CONN 128
/* Receive-only; no forwarding, no subprocess or automatic model invocation. */
extern int noemailerAuthEvaluate(const unsigned char*,size_t,const char*,const char*,const char*,char*,size_t);
typedef struct {char ip[128];time_t window;unsigned connections,messages;} Rate;
typedef struct {
 SSL_CTX*ctx;const char*db,*recipient,*user,*password;int submission,check_auth;
 pthread_mutex_t lock;pthread_cond_t idle;unsigned active;Rate rate[2048];
} Server;
typedef struct {Server*s;int fd;SSL*ssl;char ip[128];int64_t deadline;size_t read_pos,read_end;unsigned char read_buf[4096];} Conn;
static volatile sig_atomic_t stopped;
static void halt(int sig){(void)sig;stopped=1;}
static int64_t millis(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
static int sql(sqlite3*d,const char*s){return sqlite3_exec(d,s,NULL,NULL,NULL)==SQLITE_OK;}
static sqlite3 *open_db(const char*path){
 sqlite3*d=NULL;if(sqlite3_open_v2(path,&d,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,NULL)!=SQLITE_OK){sqlite3_close(d);return NULL;}
 sqlite3_busy_timeout(d,5000);if(!sql(d,"PRAGMA journal_mode=WAL;PRAGMA synchronous=FULL;CREATE TABLE IF NOT EXISTS native_inbox(id INTEGER PRIMARY KEY,sender TEXT NOT NULL,recipient TEXT NOT NULL,peer TEXT NOT NULL,auth TEXT NOT NULL,received INTEGER NOT NULL,mime BLOB NOT NULL);")){sqlite3_close(d);return NULL;}return d;
}
static int persist(Conn*c,const char*from,const unsigned char*data,size_t n,const char*auth){
 sqlite3*d=open_db(c->s->db);sqlite3_stmt*q=NULL;if(!d)return 0;
 int ok=sql(d,"BEGIN IMMEDIATE")&&sqlite3_prepare_v2(d,"INSERT INTO native_inbox(sender,recipient,peer,auth,received,mime) SELECT ?,?,?,?,unixepoch(),? WHERE (SELECT count(*) FROM native_inbox)<10000 AND (SELECT coalesce(sum(length(mime)),0) FROM native_inbox)+?<=536870912",-1,&q,NULL)==SQLITE_OK;
 if(ok)ok=sqlite3_bind_text(q,1,from,-1,SQLITE_TRANSIENT)==SQLITE_OK&&sqlite3_bind_text(q,2,c->s->recipient,-1,SQLITE_TRANSIENT)==SQLITE_OK&&sqlite3_bind_text(q,3,c->ip,-1,SQLITE_TRANSIENT)==SQLITE_OK&&sqlite3_bind_text(q,4,auth,-1,SQLITE_TRANSIENT)==SQLITE_OK&&sqlite3_bind_blob(q,5,data,(int)n,SQLITE_TRANSIENT)==SQLITE_OK&&sqlite3_bind_int64(q,6,(sqlite3_int64)n)==SQLITE_OK&&sqlite3_step(q)==SQLITE_DONE&&sqlite3_changes(d)==1;
 sqlite3_finalize(q);if(!ok||!sql(d,"COMMIT")){sql(d,"ROLLBACK");ok=0;}sqlite3_close(d);return ok;
}
static int rate(Server*s,const char*ip,int msg){
 time_t now=(time_t)(millis()/1000);int allow=0,free_slot=-1;pthread_mutex_lock(&s->lock);
 for(int i=0;i<2048;i++){Rate*r=&s->rate[i];if(!*r->ip||now-r->window>=60){if(free_slot<0)free_slot=i;continue;}
 if(!strcmp(r->ip,ip)){unsigned*n=msg?&r->messages:&r->connections;allow=*n<(msg?20u:30u);if(allow)++*n;goto done;}}
 if(free_slot>=0){Rate*r=&s->rate[free_slot];snprintf(r->ip,sizeof r->ip,"%s",ip);r->window=now;r->connections=msg?0:1;r->messages=msg?1:0;allow=1;}
done:pthread_mutex_unlock(&s->lock);return allow;
}
static int waitio(Conn*c,int ev){for(;;){int64_t left=c->deadline-millis();if(left<=0)return 0;struct pollfd p={c->fd,(short)ev,0};int k=poll(&p,1,(int)left);if(k>0)return !!(p.revents&(ev|POLLERR|POLLHUP));if(k==0||errno!=EINTR)return 0;}}
static int io(Conn*c,unsigned char*p,size_t n,int write){
 for(;;){if(millis()>=c->deadline)return -1;
 if(c->ssl){int k=write?SSL_write(c->ssl,p,(int)n):SSL_read(c->ssl,p,(int)n);if(k>0)return k;int e=SSL_get_error(c->ssl,k);if(e!=SSL_ERROR_WANT_READ&&e!=SSL_ERROR_WANT_WRITE)return -1;if(!waitio(c,e==SSL_ERROR_WANT_READ?POLLIN:POLLOUT))return -1;}
 else{ssize_t k=write?send(c->fd,p,n,MSG_NOSIGNAL):recv(c->fd,p,n,0);if(k>0)return (int)k;if(!k)return -1;if(errno==EINTR)continue;if(errno!=EAGAIN&&errno!=EWOULDBLOCK)return -1;if(!waitio(c,write?POLLOUT:POLLIN))return -1;}}
}
static int say(Conn*c,const char*s){size_t n=strlen(s),i=0;while(i<n){int k=io(c,(unsigned char*)s+i,n-i,1);if(k<=0)return 0;i+=(size_t)k;}return 1;}
static int next_byte(Conn*c,unsigned char*b){
 if(c->read_pos==c->read_end){int k=io(c,c->read_buf,sizeof c->read_buf,0);if(k<=0)return 0;c->read_pos=0;c->read_end=(size_t)k;}
 *b=c->read_buf[c->read_pos++];return 1;
}
static int line(Conn*c,unsigned char*p,size_t cap){
 if(millis()>=c->deadline)return -1;
 size_t n=0;for(;;){unsigned char b;if(!next_byte(c,&b))return -1;if(b==13){if(!next_byte(c,&b)||b!=10)return -1;p[n]=0;return (int)n;}if(b==10||b==0||b>127||n+1>=cap)return -1;p[n++]=b;}
}
static int upgrade(Conn*c){
 c->ssl=SSL_new(c->s->ctx);if(!c->ssl||!SSL_set_fd(c->ssl,c->fd))return 0;
 for(;;){if(millis()>=c->deadline)return 0;int k=SSL_accept(c->ssl);if(k==1)return 1;int e=SSL_get_error(c->ssl,k);if(e!=SSL_ERROR_WANT_READ&&e!=SSL_ERROR_WANT_WRITE)return 0;if(!waitio(c,e==SSL_ERROR_WANT_READ?POLLIN:POLLOUT))return 0;}
}
static int domain(const char*p){size_t n=strlen(p),label=0;int dot=0;if(!n||n>253)return 0;for(size_t i=0;i<n;i++){unsigned char b=p[i];if(b=='.'){if(!label||p[i-1]=='-')return 0;label=0;dot=1;}else if((!isalnum(b)&&b!='-')||(!label&&b=='-')||++label>63)return 0;}return dot&&label&&p[n-1]!='-';}
static int address(const char*p){const char*a=strchr(p,'@');if(!a||a==p||a-p>64||!domain(a+1)||p[0]=='.'||a[-1]=='.')return 0;for(const char*q=p;q<a;q++){unsigned char b=*q;if((!isalnum(b)&&!strchr(".!#$%&'*+-/=?^_{|}~",b)&&b!=96)||(b=='.'&&q>p&&q[-1]=='.'))return 0;}return strlen(p)<=254;}
static int same_mailbox(const char*a,const char*b){const char*x=strchr(a,'@'),*y=strchr(b,'@');return x&&y&&x-a==y-b&&!memcmp(a,b,(size_t)(x-a))&&!strcasecmp(x+1,y+1);}
static int parse_path(const char*arg,const char*prefix,char*out,int null_ok,int size_ok){
 size_t m=strlen(prefix);if(strncasecmp(arg,prefix,m)||arg[m]!='<')return 0;
 const char*end=strchr(arg+m+1,'>');if(!end||end-arg-m-1>254)return 0;size_t n=(size_t)(end-arg-m-1);memcpy(out,arg+m+1,n);out[n]=0;if(!n&&!null_ok)return 0;if(n&&!address(out))return 0;
 if(!end[1])return 1;
 if(!size_ok||strncasecmp(end+1," SIZE=",6))return 0;
 const char*v=end+7;size_t k=0;if(!*v)return 0;for(;*v;v++){if(!isdigit((unsigned char)*v)||k>MAX_RAW)return 0;k=k*10+(size_t)(*v-'0');}return k<=MAX_RAW;
}
static int authenticate(Server*s,const char*arg){
 if(strncasecmp(arg,"PLAIN ",6)||!s->user||!s->password)return 0;
 const char*b=arg+6;size_t n=strlen(b);if(!n||n%4||n>684)return 0;
 unsigned char decoded[516];int k=EVP_DecodeBlock(decoded,(const unsigned char*)b,(int)n);if(k<0)return 0;
 if(b[n-1]=='=')k--;
 if(b[n-2]=='=')k--;
 int good=0;if(k>2&&decoded[0]==0){unsigned char*sep=memchr(decoded+1,0,(size_t)k-1);if(sep){size_t u=(size_t)(sep-decoded-1),p=(size_t)(decoded+k-sep-1);good=u==strlen(s->user)&&p==strlen(s->password)&&!CRYPTO_memcmp(decoded+1,s->user,u)&&!CRYPTO_memcmp(sep+1,s->password,p);}}OPENSSL_cleanse(decoded,sizeof decoded);return good;
}
static void *session(void*arg){
 Conn*c=arg;Server*s=c->s;char sender[255]="",target[255],helo[254]="";unsigned char buf[1002];int greeted=0,mail=0,rcpt=0,authed=0;unsigned failures=0;
 c->deadline=millis()+10000;if(!say(c,"220 noemailer ESMTP\r\n"))goto done;
 for(unsigned i=0;i<200&&!stopped;i++){c->deadline=millis()+30000;int n=line(c,buf,513);if(n<0||n>510)break;char*arg_=(char*)buf,*verb=arg_,*space=strchr(arg_,' ');if(space){*space=0;arg_=space+1;}else arg_+=strlen(arg_);
  const char*response="500 unsupported command\r\n";
  if(!strcasecmp(verb,"QUIT")){say(c,"221 bye\r\n");break;}
  if(!strcasecmp(verb,"NOOP"))response="250 OK\r\n";
  else if(!strcasecmp(verb,"EHLO")||!strcasecmp(verb,"HELO")){if(!*arg_||strlen(arg_)>=sizeof helo){response="501 invalid HELO\r\n";}else{strcpy(helo,arg_);greeted=1;mail=rcpt=0;
   if(!strcasecmp(verb,"HELO"))response="250 noemailer\r\n";
   else if(!c->ssl)response="250-noemailer\r\n250-SIZE 2097152\r\n250 STARTTLS\r\n";
   else if(s->submission)response="250-noemailer\r\n250-SIZE 2097152\r\n250 AUTH PLAIN\r\n";
   else response="250-noemailer\r\n250 SIZE 2097152\r\n";}}
  else if(!strcasecmp(verb,"STARTTLS")){if(!greeted||c->ssl||*arg_||mail){response="503 bad sequence\r\n";}else{if(c->read_pos!=c->read_end){say(c,"554 unexpected plaintext after STARTTLS\r\n");break;}if(!say(c,"220 begin TLS\r\n"))break;c->deadline=millis()+15000;if(!upgrade(c))break;greeted=mail=rcpt=authed=0;*helo=0;continue;}}
  else if(!strcasecmp(verb,"AUTH")){if(!s->submission||!greeted||!c->ssl||mail||authed)response="503 AUTH unavailable\r\n";else if(authenticate(s,arg_)){authed=1;response="235 authenticated\r\n";}else{response="535 authentication failed\r\n";if(++failures>=3){say(c,response);break;}}}
  else if(!strcasecmp(verb,"RSET")){mail=rcpt=0;response="250 reset\r\n";}
  else if(!greeted)response="503 HELO first\r\n";
  else if(s->submission&&(!c->ssl||!authed))response="530 TLS and authentication required\r\n";
  else if(!strcasecmp(verb,"MAIL")){mail=rcpt=0;if(parse_path(arg_,"FROM:",sender,1,1)){mail=1;response="250 sender OK\r\n";}else response="501 invalid sender or SIZE\r\n";}
  else if(!strcasecmp(verb,"RCPT")){if(!mail)response="503 MAIL first\r\n";else if(!parse_path(arg_,"TO:",target,0,0))response="501 invalid recipient\r\n";else if(!same_mailbox(target,s->recipient))response="550 relay denied\r\n";else{rcpt=1;response="250 recipient OK\r\n";}}
  else if(!strcasecmp(verb,"DATA")&&!*arg_){if(!mail||!rcpt)response="503 envelope incomplete\r\n";else if(!rate(s,c->ip,1)){mail=rcpt=0;response="451 rate limited\r\n";}else{unsigned char*raw=malloc(MAX_RAW);if(!raw){response="452 storage unavailable\r\n";}else{size_t used=0;int valid=1;if(!say(c,"354 end with dot\r\n")){free(raw);break;}c->deadline=millis()+60000;
    for(;;){int k=line(c,buf,sizeof buf);if(k<0){valid=0;break;}if(k==1&&buf[0]=='.')break;size_t off=buf[0]=='.'&&k>0?1:0;size_t len=(size_t)k-off;if(len>998||used+len+2>MAX_RAW){valid=0;break;}memcpy(raw+used,buf+off,len);used+=len;raw[used++]=13;raw[used++]=10;}
    if(!valid){free(raw);say(c,"552 invalid or oversized DATA\r\n");break;}
    char auth[256]="not-evaluated";if(s->check_auth)noemailerAuthEvaluate(raw,used,c->ip,sender,helo,auth,sizeof auth);
    /* Advisory only: authentication errors are never promoted to pass. */
    response=persist(c,sender,raw,used,auth)?"250 stored\r\n":"452 storage unavailable\r\n";free(raw);mail=rcpt=0;c->deadline=millis()+10000;}}}
  if(!say(c,response))break;
 }
done:if(c->ssl)SSL_free(c->ssl);close(c->fd);free(c);pthread_mutex_lock(&s->lock);s->active--;pthread_cond_broadcast(&s->idle);pthread_mutex_unlock(&s->lock);return NULL;
}
int noemailerInboundRun(const char*db,const char*recipient,const char*host,const char*port,const char*cert,const char*key,int submission,int check_auth){
 if(!address(recipient))return 2;
 Server s={0};s.db=db;s.recipient=recipient;s.submission=submission;s.check_auth=check_auth;s.user=getenv("NOEMAILER_INBOUND_USER");s.password=getenv("NOEMAILER_INBOUND_PASSWORD");
 if(submission&&(!s.user||!*s.user||!s.password||strlen(s.password)<16))return 2;
 sqlite3*d=open_db(db);if(!d)return 1;sqlite3_close(d);
 s.ctx=SSL_CTX_new(TLS_server_method());if(!s.ctx)return 1;int fd=-1,result=1;
 if(!SSL_CTX_set_min_proto_version(s.ctx,TLS1_2_VERSION)||SSL_CTX_use_certificate_chain_file(s.ctx,cert)!=1||SSL_CTX_use_PrivateKey_file(s.ctx,key,SSL_FILETYPE_PEM)!=1||SSL_CTX_check_private_key(s.ctx)!=1)goto done;
 struct addrinfo hints={0},*list=NULL;hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_STREAM;hints.ai_flags=AI_NUMERICSERV|AI_NUMERICHOST;
 if(getaddrinfo(host,port,&hints,&list))goto done;
 for(struct addrinfo*a=list;a;a=a->ai_next){fd=socket(a->ai_family,a->ai_socktype,a->ai_protocol);if(fd<0)continue;int yes=1;setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);if(!bind(fd,a->ai_addr,a->ai_addrlen)&&!listen(fd,128))break;close(fd);fd=-1;}freeaddrinfo(list);if(fd<0)goto done;
 pthread_mutex_init(&s.lock,NULL);pthread_cond_init(&s.idle,NULL);signal(SIGINT,halt);signal(SIGTERM,halt);signal(SIGPIPE,SIG_IGN);stopped=0;
 while(!stopped){struct pollfd p={fd,POLLIN,0};int r=poll(&p,1,500);if(r<0){if(errno==EINTR)continue;break;}if(!r)continue;
  struct sockaddr_storage addr;socklen_t al=sizeof addr;int sock=accept(fd,(struct sockaddr*)&addr,&al);if(sock<0)continue;
  Conn*c=calloc(1,sizeof *c);if(!c){close(sock);continue;}c->s=&s;c->fd=sock;int flags=fcntl(sock,F_GETFL,0);
  if(flags<0||fcntl(sock,F_SETFL,flags|O_NONBLOCK)<0||getnameinfo((struct sockaddr*)&addr,al,c->ip,sizeof c->ip,NULL,0,NI_NUMERICHOST)||!rate(&s,c->ip,0)){close(sock);free(c);continue;}
  pthread_mutex_lock(&s.lock);if(s.active>=MAX_CONN){pthread_mutex_unlock(&s.lock);close(sock);free(c);continue;}s.active++;pthread_mutex_unlock(&s.lock);
  pthread_t t;if(pthread_create(&t,NULL,session,c)){pthread_mutex_lock(&s.lock);s.active--;pthread_mutex_unlock(&s.lock);close(sock);free(c);}else pthread_detach(t);
 }
 pthread_mutex_lock(&s.lock);while(s.active)pthread_cond_wait(&s.idle,&s.lock);pthread_mutex_unlock(&s.lock);pthread_cond_destroy(&s.idle);pthread_mutex_destroy(&s.lock);result=stopped?0:1;
done:if(fd>=0)close(fd);SSL_CTX_free(s.ctx);return result;
}
