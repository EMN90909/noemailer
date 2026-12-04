/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include <libpq-fe.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
/* Experimental single-host adapter: NoeSQL stores metadata; a private local
 * directory stores immutable MIME blobs. All operators must use the same lock.
 * Never point ordinary PostgreSQL traffic at this loopback-only adapter. */
#define LIMIT (2u*1024u*1024u)
#define JOB_LIMIT 256
typedef struct {PGconn*db;int dir,lock;} Queue;
static int good(PGresult*r){return r&&PQresultStatus(r)==PGRES_TUPLES_OK;}
static int exec1(Queue*q,const char*sql){PGresult*r=PQexec(q->db,sql);int ok=r&&PQresultStatus(r)==PGRES_COMMAND_OK&&!strcmp(PQcmdTuples(r),"1");PQclear(r);return ok;}
static int lockq(Queue*q){while(flock(q->lock,LOCK_EX)<0){if(errno!=EINTR)return 0;}if(PQstatus(q->db)!=CONNECTION_OK){flock(q->lock,LOCK_UN);return 0;}return 1;}
static void unlockq(Queue*q){flock(q->lock,LOCK_UN);}
static int hexid(const unsigned char*p){if(!p)return 0;for(int i=0;i<32;i++)if(!p[i]||!strchr("0123456789abcdef",p[i]))return 0;return 1;}
static int newid(char out[33]){unsigned char b[16];if(RAND_bytes(b,16)!=1)return 0;for(int i=0;i<16;i++){static const char h[]="0123456789abcdef";out[2*i]=h[b[i]>>4];out[2*i+1]=h[b[i]&15];}out[32]=0;return 1;}
static int private_fd(int fd,int directory){struct stat st;if(fstat(fd,&st))return 0;return (directory?S_ISDIR(st.st_mode):S_ISREG(st.st_mode))&&st.st_uid==geteuid()&&!(st.st_mode&077);}
static int fullio(int fd,unsigned char*p,size_t n,int writing){size_t i=0;while(i<n){ssize_t k=writing?write(fd,p+i,n-i):read(fd,p+i,n-i);if(k<0&&errno==EINTR)continue;if(k<=0)return 0;i+=(size_t)k;}return 1;}
static int countfiles(Queue*q){int fd=openat(q->dir,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);if(fd<0)return -1;DIR*d=fdopendir(fd);if(!d){close(fd);return -1;}int n=0;struct dirent*e;errno=0;while((e=readdir(d)))if(strlen(e->d_name)==32&&hexid((const unsigned char*)e->d_name))n++;int err=errno;closedir(d);return err?-1:n;}
static int digest(const unsigned char*p,size_t n,unsigned char*out){unsigned int size=0;return EVP_Digest(p,n,out,&size,EVP_sha256(),NULL)==1&&size==32;}
static int store(Queue*q,const char*id,const unsigned char*a,size_t an,const unsigned char*b,size_t bn,const unsigned char*m,size_t mn){
 if(!a||!b||!m||!an||an>254||!bn||bn>254||!mn||mn>LIMIT)return 0;
 size_t size=12+an+bn+mn;unsigned char*p=malloc(size);if(!p)return 0;memcpy(p,"NQM1",4);p[4]=(unsigned char)(an>>8);p[5]=(unsigned char)an;p[6]=(unsigned char)(bn>>8);p[7]=(unsigned char)bn;for(int i=0;i<4;i++)p[8+i]=(unsigned char)(mn>>(24-8*i));memcpy(p+12,a,an);memcpy(p+12+an,b,bn);memcpy(p+12+an+bn,m,mn);
 unsigned char hash[32];int fd=openat(q->dir,id,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
 int ok=fd>=0&&digest(p,size,hash)&&fullio(fd,p,size,1)&&fullio(fd,hash,32,1)&&fsync(fd)==0;if(fd>=0&&close(fd))ok=0;
 free(p);if(!ok)return 0;return fsync(q->dir)==0;
}
static int load(Queue*q,const char*id,unsigned char*a,size_t ac,unsigned char*b,size_t bc,unsigned char*m,size_t mc,size_t*lens){
 int fd=openat(q->dir,id,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return 0;struct stat st;
 if(!private_fd(fd,0)||fstat(fd,&st)||st.st_size<47||st.st_size>12+508+LIMIT+32){close(fd);return 0;}
 size_t size=(size_t)st.st_size-32;unsigned char*p=malloc(size);unsigned char hash[32],expected[32];int ok=p&&fullio(fd,p,size,0)&&fullio(fd,hash,32,0)&&digest(p,size,expected)&&!CRYPTO_memcmp(hash,expected,32)&&!memcmp(p,"NQM1",4);close(fd);
 if(ok){size_t an=(size_t)p[4]*256+p[5],bn=(size_t)p[6]*256+p[7],mn=0;for(int i=0;i<4;i++)mn=mn*256+p[8+i];ok=an&&an<=254&&bn&&bn<=254&&mn&&mn<=LIMIT&&an<=ac&&bn<=bc&&mn<=mc&&size==12+an+bn+mn;
  if(ok){memcpy(a,p+12,an);memcpy(b,p+12+an,bn);memcpy(m,p+12+an+bn,mn);lens[0]=an;lens[1]=bn;lens[2]=mn;}}
 free(p);return ok;
}
intptr_t noemailerNoeOpen(const char*path){
 if(!path||!*path||!getenv("NOEMAILER_NOESQL_EXPERIMENTAL")||strcmp(getenv("NOEMAILER_NOESQL_EXPERIMENTAL"),"1"))return -1;
 const char*port=getenv("NOEMAILER_NOESQL_PORT"),*user=getenv("NOEMAILER_NOESQL_USER"),*db=getenv("NOEMAILER_NOESQL_DB"),*pw=getenv("NOEMAILER_NOESQL_PASSWORD");
 if(!port||!user||!*user||!db||!*db||!pw||strlen(pw)<16)return -1;
 Queue*q=calloc(1,sizeof *q);if(!q)return -1;q->dir=q->lock=-1;
 q->dir=open(path,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(q->dir<0||!private_fd(q->dir,1))goto fail;
 q->lock=openat(q->dir,".queue.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);if(q->lock<0||!private_fd(q->lock,0))goto fail;
 const char*keys[]={"host","hostaddr","port","user","dbname","password","sslmode","connect_timeout",NULL};const char*values[]={"127.0.0.1","127.0.0.1",port,user,db,pw,"disable","5",NULL};
 q->db=PQconnectdbParams(keys,values,0);if(!q->db||PQstatus(q->db)!=CONNECTION_OK)goto fail;
 /* Provision schema explicitly with NoeSQL CLI. No DDL on connection. */
 PGresult*r=PQexec(q->db,"SELECT id,state,attempts,due,token,code FROM mail_queue LIMIT 1");int ok=good(r);PQclear(r);if(!ok)goto fail;
 return (intptr_t)q;
fail:if(q->db)PQfinish(q->db);if(q->lock>=0)close(q->lock);if(q->dir>=0)close(q->dir);free(q);return -1;
}
int noemailerNoeClose(uintptr_t h){Queue*q=(Queue*)h;if(!q)return 0;PQfinish(q->db);close(q->lock);close(q->dir);free(q);return 1;}
int noemailerNoeEnqueue(uintptr_t h,const unsigned char*a,size_t an,const unsigned char*b,size_t bn,const unsigned char*m,size_t mn,unsigned char*out){
 Queue*q=(Queue*)h;char id[33],sql[256];int result=-1;if(!q||!out||!newid(id)||!lockq(q))return -1;
 int files=countfiles(q);if(files<0||files>=JOB_LIMIT)goto done;
 /* Publish and sync payload first. If metadata commit is ambiguous, retain
  * the file; an orphan is safe, a missing accepted payload is not. */
 if(!store(q,id,a,an,b,bn,m,mn))goto done;
 snprintf(sql,sizeof sql,"INSERT INTO mail_queue (id,state,attempts,due,token,code) VALUES ('%s',0,0,%lld,'-',0)",id,(long long)time(NULL));
 if(exec1(q,sql)){memcpy(out,id,32);result=1;}
done:unlockq(q);return result;
}
static int integer(const char*s,long long*out){char*end;errno=0;long long v=strtoll(s,&end,10);if(errno||end==s||*end)return 0;*out=v;return 1;}
int noemailerNoeClaim(uintptr_t h,unsigned char*job,unsigned char*token,unsigned char*a,size_t ac,unsigned char*b,size_t bc,unsigned char*m,size_t mc,size_t*lens){
 Queue*q=(Queue*)h;char id[33],claim[33],sql[256];int result=-1;if(!q||!job||!token||!a||!b||!m||!lens||!newid(claim)||!lockq(q))return -1;
 PGresult*r=PQexec(q->db,"SELECT id,attempts,due FROM mail_queue WHERE state = 0 ORDER BY due LIMIT 1");
 if(good(r)&&PQntuples(r)==0){result=0;goto done;}
 if(!good(r)||PQntuples(r)!=1||PQgetlength(r,0,0)!=32||!hexid((unsigned char*)PQgetvalue(r,0,0)))goto done;
 long long attempt,due;if(!integer(PQgetvalue(r,0,1),&attempt)||!integer(PQgetvalue(r,0,2),&due)||attempt<0||attempt>=8)goto done;
 if(due>(long long)time(NULL)){result=0;goto done;}
 memcpy(id,PQgetvalue(r,0,0),32);id[32]=0;if(!load(q,id,a,ac,b,bc,m,mc,lens))goto done;
 snprintf(sql,sizeof sql,"UPDATE mail_queue SET state = 1, attempts = %lld, token = '%s' WHERE id = '%s'",attempt+1,claim,id);
 if(!exec1(q,sql))goto done;
 memcpy(job,id,32);memcpy(token,claim,32);lens[3]=(size_t)attempt+1;result=1;
done:PQclear(r);unlockq(q);return result;
}
int noemailerNoeFinish(uintptr_t h,const unsigned char*job,const unsigned char*token,int state,int code,int delay){
 Queue*q=(Queue*)h;if(!q||!hexid(job)||!hexid(token)||state<0||state>4||state==1||delay<0||delay>86400||!lockq(q))return -1;
 char sql[300];snprintf(sql,sizeof sql,"SELECT state,attempts,token FROM mail_queue WHERE id = '%.*s'",32,job);
 PGresult*r=PQexec(q->db,sql);int result=-1;long long attempt,s;
 if(good(r)&&PQntuples(r)==1&&integer(PQgetvalue(r,0,0),&s)&&s==1&&integer(PQgetvalue(r,0,1),&attempt)&&attempt>=1&&attempt<=8&&PQgetlength(r,0,2)==32&&!memcmp(PQgetvalue(r,0,2),token,32)){
  if(!state&&attempt>=8)state=3;
  snprintf(sql,sizeof sql,"UPDATE mail_queue SET state = %d, code = %d, due = %lld, token = '-' WHERE id = '%.*s'",state,code,(long long)time(NULL)+delay,32,job);
  if(exec1(q,sql))result=1;}
 PQclear(r);unlockq(q);return result;
}
int noemailerNoeRecover(uintptr_t h){Queue*q=(Queue*)h;if(!q||!lockq(q))return -1;PGresult*r=PQexec(q->db,"UPDATE mail_queue SET state = 4, token = '-' WHERE state = 1");long long n;int result=r&&PQresultStatus(r)==PGRES_COMMAND_OK&&integer(PQcmdTuples(r),&n)&&n>=0&&n<=JOB_LIMIT?(int)n:-1;PQclear(r);unlockq(q);return result;}
int noemailerNoeStatus(uintptr_t h,int counts[5]){Queue*q=(Queue*)h;if(!q||!counts||!lockq(q))return 0;memset(counts,0,5*sizeof(int));PGresult*r=PQexec(q->db,"SELECT state FROM mail_queue LIMIT 512");int ok=good(r)&&PQntuples(r)<=JOB_LIMIT;long long v;
 if(ok)for(int i=0;i<PQntuples(r);i++){if(!integer(PQgetvalue(r,i,0),&v)||v<0||v>4){ok=0;break;}counts[v]++;}
 PQclear(r);unlockq(q);return ok;}
