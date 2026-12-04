/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "smtp.h"
#include <openssl/ssl.h>
#include <sqlite3.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <signal.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define MAX_BODY (2u*1024u*1024u)
typedef struct {SSL_CTX* ctx;const char* recipient;const char* db;int implicit,mx;const char* hostname;unsigned max;atomic_uint active;} Server;
typedef struct {Server* server;int fd;SSL* ssl;int64_t deadline;} Client;
static int64_t now(void) {
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t))return -1;
    return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;
}
static int live(Client* c){int64_t t=now();return t>=0&&t<c->deadline;}
static int writeall(Client* c,const char* p,size_t n) {
    while(n&&live(c)) {
        int k=c->ssl?SSL_write(c->ssl,p,(int)n):(int)send(c->fd,p,n,MSG_NOSIGNAL);
        if(k<=0)return 0;
        p+=k;n-=(size_t)k;
    }
    return !n;
}
static int say(Client* c,const char* text){return writeall(c,text,strlen(text));}
static int readline(Client* c,char* out,size_t cap) {
    size_t n=0;
    while(n+1<cap&&live(c)) {
        unsigned char b;
        int k=c->ssl?SSL_read(c->ssl,&b,1):(int)recv(c->fd,&b,1,0);
        if(k!=1||!b)return -1;
        if(b=='\n'){
            if(!n||out[n-1]!='\r')return -1;
            out[n-1]=0;
            return (int)n-1;
        }
        if(n&&out[n-1]=='\r')return -1;
        out[n++]=(char)b;
    }
    return -1;
}
static int upgrade(Client* c) {
    c->ssl=SSL_new(c->server->ctx);
    return c->ssl&&SSL_set_fd(c->ssl,c->fd)==1&&SSL_accept(c->ssl)==1;
}
static int sql(sqlite3* db,const char* s){return sqlite3_exec(db,s,0,0,0)==SQLITE_OK;}
static sqlite3* open_db(const char* path) {
    sqlite3* db=0;
    if(sqlite3_open_v2(path,&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,0)!=SQLITE_OK){sqlite3_close(db);return 0;}
    sqlite3_busy_timeout(db,5000);
    if(!sql(db,"PRAGMA journal_mode=WAL;PRAGMA synchronous=FULL;CREATE TABLE IF NOT EXISTS native_smtp_inbox(id TEXT PRIMARY KEY,sender TEXT NOT NULL,recipient TEXT NOT NULL,received INTEGER NOT NULL,mime BLOB NOT NULL);")){sqlite3_close(db);return 0;}
    return db;
}
static int store(Client* c,const char* sender,const char* recipient,const char* data,size_t n) {
    sqlite3* db=open_db(c->server->db);
    if(!db)return 0;
    sqlite3_stmt* stmt=0;
    int ok=sql(db,"BEGIN IMMEDIATE")&&sqlite3_prepare_v2(db,
        "INSERT INTO native_smtp_inbox SELECT lower(hex(randomblob(16))),?,?,unixepoch(),? WHERE (SELECT count(*) FROM native_smtp_inbox)<10000 AND (SELECT coalesce(sum(length(mime)),0) FROM native_smtp_inbox)+?<=536870912",
        -1,&stmt,0)==SQLITE_OK&&sqlite3_bind_text(stmt,1,sender,-1,SQLITE_TRANSIENT)==SQLITE_OK&&
        sqlite3_bind_text(stmt,2,recipient,-1,SQLITE_TRANSIENT)==SQLITE_OK&&
        sqlite3_bind_blob(stmt,3,data,(int)n,SQLITE_TRANSIENT)==SQLITE_OK&&
        sqlite3_bind_int64(stmt,4,(sqlite3_int64)n)==SQLITE_OK&&
        sqlite3_step(stmt)==SQLITE_DONE&&sqlite3_changes(db)==1;
    sqlite3_finalize(stmt);
    if(!ok||!sql(db,"COMMIT")){sql(db,"ROLLBACK");ok=0;}
    sqlite3_close(db);
    return ok;
}
static int address(const char* row,const char* prefix,char out[255],int empty) {
    size_t k=strlen(prefix),n=strlen(row);
    if(n<k+1||strncasecmp(row,prefix,k)||row[n-1]!='>')return 0;
    size_t count=n-k-1;
    if(count>254||!noemailerSmtpMailbox((const uint8_t*)row+k,count,empty))return 0;
    memcpy(out,row+k,count);out[count]=0;return 1;
}
static void* session(void* arg) {
    Client* c=arg;
    char row[1004],sender[255],target[255];
    int greeted=0,mail=0,rcpt=0,utf8=0,bit8=0;
    char response[512];
    char* body=0;
    c->deadline=now()+300000;
    if(c->server->implicit&&!upgrade(c))goto done;
    snprintf(response,sizeof response,"220 %s NoeMailer ESMTP\r\n",c->server->hostname);
    if(!say(c,response))goto done;
    for(int commands=0;commands<1000&&live(c);commands++) {
        if(readline(c,row,513)<0)break;
        if(!strcasecmp(row,"QUIT")){say(c,"221 bye\r\n");break;}
        if(!strncasecmp(row,"EHLO ",5)&&row[5]) {
            greeted=1;mail=rcpt=utf8=bit8=0;
            snprintf(response,sizeof response,"250-%s\r\n%s250-SMTPUTF8\r\n250-8BITMIME\r\n250 SIZE 2097152\r\n",c->server->hostname,c->ssl?"":"250-STARTTLS\r\n");
            if(!say(c,response))break;
        } else if(!strncasecmp(row,"HELO ",5)&&row[5]) {
            greeted=1;mail=rcpt=0;snprintf(response,sizeof response,"250 %s\r\n",c->server->hostname);if(!say(c,response))break;
        } else if(!strcasecmp(row,"NOOP")) {
            if(!say(c,"250 OK\r\n"))break;
        } else if(!strcasecmp(row,"RSET")) {
            mail=rcpt=0;if(!say(c,"250 reset\r\n"))break;
        } else if(!strcasecmp(row,"STARTTLS")) {
            if(!greeted||c->ssl||mail){if(!say(c,"503 bad sequence\r\n"))break;continue;}
            if(!say(c,"220 begin TLS\r\n")||!upgrade(c))break;
            greeted=mail=rcpt=utf8=bit8=0;
        } else if(!greeted) {
            if(!say(c,"503 EHLO first\r\n"))break;
        } else if(!c->ssl&&!c->server->mx) {
            if(!say(c,"530 TLS required\r\n"))break;
        } else if(!strncasecmp(row,"MAIL FROM:",10)) {
            mail=rcpt=0;
            utf8=bit8=0;
            char* end=strchr(row+10,'>');
            int invalid=0,large=0,size_seen=0;
            if(end&&end[1]) {
                char* p=end+1;
                while(*p){
                    if(*p!=' '){invalid=1;break;}
                    p++;
                    size_t n=strcspn(p," ");
                    if(n==8&&!strncasecmp(p,"SMTPUTF8",8)&&!utf8)utf8=1;
                    else if(n==13&&!strncasecmp(p,"BODY=8BITMIME",13)&&!bit8)bit8=1;
                    else if(n>5&&!strncasecmp(p,"SIZE=",5)&&!size_seen){
                        size_seen=1;
                        unsigned long long value=0;
                        for(size_t j=5;j<n;j++){
                            if(p[j]<'0'||p[j]>'9'){invalid=1;break;}
                            if(value>MAX_BODY){large=1;break;}
                            value=value*10+(unsigned)(p[j]-'0');
                        }
                        if(value>MAX_BODY)large=1;
                    }else {invalid=1;break;}
                    p+=n;
                }
                end[1]=0;
            }
            if(invalid||large){if(!say(c,large?"552 too large\r\n":"501 unsupported parameter\r\n"))break;continue;}
            if(!address(row,"MAIL FROM:<",sender,1)||(!utf8&&noemailerSmtpHas8bit((const uint8_t*)sender,strlen(sender)))){if(!say(c,"501 invalid sender\r\n"))break;continue;}
            mail=1;if(!say(c,"250 sender OK\r\n"))break;
        } else if(!strncasecmp(row,"RCPT TO:",8)) {
            if(!mail){if(!say(c,"503 MAIL first\r\n"))break;continue;}
            if(!address(row,"RCPT TO:<",target,0)||strcmp(target,c->server->recipient)||(!utf8&&noemailerSmtpHas8bit((const uint8_t*)target,strlen(target)))){
                if(!say(c,"550 recipient unavailable\r\n"))break;
                continue;
            }
            rcpt=1;if(!say(c,"250 recipient OK\r\n"))break;
        } else if(!strcasecmp(row,"DATA")) {
            if(!mail||!rcpt){if(!say(c,"503 envelope incomplete\r\n"))break;continue;}
            body=malloc(MAX_BODY+1);
            if(!body){if(!say(c,"452 busy\r\n"))break;continue;}
            if(!say(c,"354 end with dot\r\n"))break;
            size_t total=0;
            for(;;) {
                int len=readline(c,row,sizeof row);
                if(len<0)goto done;
                if(len==1&&row[0]=='.')break;
                const char* p=row;
                if(len&&row[0]=='.'){p++;len--;}
                if(len>998||total+(size_t)len+2>MAX_BODY){say(c,"552 too large\r\n");goto done;}
                memcpy(body+total,p,(size_t)len);total+=(size_t)len;
                body[total++]='\r';body[total++]='\n';
            }
            if(!noemailerSmtpValidateMessage((const uint8_t*)body,total)||
               (noemailerSmtpHas8bit((const uint8_t*)body,total)&&(!utf8||!bit8))){
                free(body);body=0;mail=rcpt=0;
                if(!say(c,"554 unsupported message encoding\r\n"))break;
                continue;
            }
            int ok=store(c,sender,c->server->recipient,body,total);
            free(body);body=0;mail=rcpt=0;
            if(!say(c,ok?"250 stored\r\n":"452 storage unavailable\r\n"))break;
        } else {
            if(!say(c,"502 unsupported\r\n"))break;
        }
    }
done:
    free(body);
    if(c->ssl)SSL_free(c->ssl);
    close(c->fd);
    atomic_fetch_sub(&c->server->active,1);
    free(c);
    return 0;
}
static int serve(unsigned port,const char* recipient,const char* db,const char* cert,const char* key,int implicit,unsigned workers,int mx,const char* hostname) {
    if(!hostname||!*hostname||strlen(hostname)>253||strspn(hostname,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-")!=strlen(hostname)||!port||port>65535||!recipient||!db||!*db||!strcmp(db,":memory:")||
       !cert||!key||!workers||workers>32||!noemailerSmtpMailbox((const uint8_t*)recipient,strlen(recipient),0))return 1;
    sqlite3* check=open_db(db);
    if(!check)return 1;
    sqlite3_close(check);
    SSL_CTX* ctx=SSL_CTX_new(TLS_server_method());
    if(!ctx||SSL_CTX_set_min_proto_version(ctx,TLS1_2_VERSION)!=1||
       SSL_CTX_use_certificate_chain_file(ctx,cert)!=1||SSL_CTX_use_PrivateKey_file(ctx,key,SSL_FILETYPE_PEM)!=1||
       SSL_CTX_check_private_key(ctx)!=1){SSL_CTX_free(ctx);return 1;}
    Server server={.ctx=ctx,.recipient=recipient,.db=db,.implicit=implicit,.mx=mx,.hostname=hostname,.max=workers,.active=0};
    int fd=socket(AF_INET,SOCK_STREAM,0);
    int one=1;
    struct sockaddr_in a={.sin_family=AF_INET,.sin_port=htons((uint16_t)port),.sin_addr.s_addr=htonl(mx?INADDR_ANY:INADDR_LOOPBACK)};
    if(fd<0||setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one)||bind(fd,(struct sockaddr*)&a,sizeof a)||listen(fd,32)){
        if(fd>=0)close(fd);
        SSL_CTX_free(ctx);return 1;
    }
    fprintf(stderr,"NoeMailer listening on %s:%u\n",mx?"0.0.0.0":"127.0.0.1",port);
    for(;;) {
        int client=accept(fd,0,0);
        if(client<0){if(errno==EINTR)continue;break;}
        struct timeval timeout={.tv_sec=10,.tv_usec=0};
        if(fcntl(client,F_SETFD,FD_CLOEXEC)<0||
           setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout)||
           setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout)||
           atomic_load(&server.active)>=server.max){close(client);continue;}
        Client* c=calloc(1,sizeof *c);
        if(!c){close(client);continue;}
        c->server=&server;c->fd=client;
        atomic_fetch_add(&server.active,1);
        pthread_t thread;
        if(pthread_create(&thread,0,session,c)){atomic_fetch_sub(&server.active,1);close(client);free(c);continue;}
        pthread_detach(thread);
    }
    close(fd);
    while(atomic_load(&server.active)) {struct timespec t={0,10000000};nanosleep(&t,0);}
    SSL_CTX_free(ctx);
    return 1;
}

int noemailerSmtpServe(unsigned port,const char* recipient,const char* db,const char* cert,const char* key,int implicit,unsigned workers) {
    return serve(port,recipient,db,cert,key,implicit,workers,0,"localhost");
}
int noemailerSmtpServeMX(unsigned port,const char* hostname,const char* recipient,const char* db,const char* cert,const char* key,unsigned workers) {
    return serve(port,recipient,db,cert,key,0,workers,1,hostname);
}
