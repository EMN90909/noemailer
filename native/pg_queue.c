/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#include <libpq-fe.h>
#include <openssl/rand.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#define LIMIT 26214400u
static int cmd(PGconn *c,const char *sql){PGresult*r=PQexec(c,sql);int ok=r&&PQresultStatus(r)==PGRES_COMMAND_OK;PQclear(r);return ok;}
static int ok(PGresult*r){return r&&PQresultStatus(r)==PGRES_TUPLES_OK;}
static int id(char out[33]){unsigned char b[16];static const char hex[]="0123456789abcdef";if(RAND_bytes(b,sizeof b)!=1)return 0;for(int i=0;i<16;i++){out[2*i]=hex[b[i]>>4];out[2*i+1]=hex[b[i]&15];}out[32]=0;return 1;}
static int text(char *out,size_t cap,const unsigned char *p,size_t n){if(!p||!n||n>=cap||memchr(p,0,n))return 0;memcpy(out,p,n);out[n]=0;return 1;}
static int token(char out[33],const unsigned char *p){if(!p)return 0;for(int i=0;i<32;i++)if(!strchr("0123456789abcdef",p[i])||!p[i])return 0;memcpy(out,p,32);out[32]=0;return 1;}
/* DSN is an operator secret. Force verify-full; never inherit insecure defaults. */
intptr_t noemailerPgOpen(const char *dsn){
 if(!dsn||!*dsn)return -1;
 const char *keys[]={"dbname","sslmode","connect_timeout","options",NULL};
 const char *vals[]={dsn,"verify-full","5","-c statement_timeout=15000 -c lock_timeout=10000",NULL};
 PGconn*c=PQconnectdbParams(keys,vals,1);
 if(!c||PQstatus(c)!=CONNECTION_OK||!PQsslInUse(c)){if(c)PQfinish(c);return -1;}
 if(!cmd(c,"CREATE TABLE IF NOT EXISTS noemailer_jobs(id text PRIMARY KEY,sender text NOT NULL,recipient text NOT NULL,mime bytea NOT NULL,state integer NOT NULL DEFAULT 0 CHECK(state BETWEEN 0 AND 4),attempts integer NOT NULL DEFAULT 0,due timestamptz NOT NULL DEFAULT clock_timestamp(),token text,code integer); CREATE INDEX IF NOT EXISTS noemailer_due ON noemailer_jobs(state,due)")){PQfinish(c);return -1;}
 return (intptr_t)c;
}
int noemailerPgClose(uintptr_t h){if(!h)return 0;PQfinish((PGconn*)h);return 1;}
int noemailerPgEnqueue(uintptr_t h,const unsigned char*from,size_t fn,const unsigned char*to,size_t tn,const unsigned char*mime,size_t n,unsigned char*out){
 PGconn*c=(PGconn*)h;char a[255],b[255],key[33];if(!c||!out||!mime||!n||n>LIMIT||!text(a,sizeof a,from,fn)||!text(b,sizeof b,to,tn)||!id(key)||!cmd(c,"BEGIN"))return -1;
 PGresult*r=PQexec(c,"SELECT pg_advisory_xact_lock(684902132)");int good=ok(r);PQclear(r);
 if(good){const char*values[]={key,a,b,(const char*)mime};int lengths[]={0,0,0,(int)n},formats[]={0,0,0,1};Oid types[]={25,25,25,17};
 r=PQexecParams(c,"INSERT INTO noemailer_jobs(id,sender,recipient,mime) SELECT $1,$2,$3,$4 WHERE (SELECT count(*) FROM noemailer_jobs)<10000 AND (SELECT coalesce(sum(octet_length(mime)),0) FROM noemailer_jobs)+octet_length($4)<=536870912 RETURNING id",4,types,values,lengths,formats,0);
 good=ok(r)&&PQntuples(r)==1;PQclear(r);}
 if(!good||!cmd(c,"COMMIT")){cmd(c,"ROLLBACK");return -1;}memcpy(out,key,32);return 1;
}
int noemailerPgClaim(uintptr_t h,unsigned char*job,unsigned char*claim,unsigned char*from,size_t fc,unsigned char*to,size_t tc,unsigned char*mime,size_t mc,size_t*lens){
 PGconn*c=(PGconn*)h;char key[33];if(!c||!job||!claim||!from||!to||!mime||!lens||!id(key)||!cmd(c,"BEGIN"))return -1;
 const char*v[]={key};PGresult*r=PQexecParams(c,"WITH candidate AS (SELECT id FROM noemailer_jobs WHERE state=0 AND due<=clock_timestamp() ORDER BY due,id LIMIT 1 FOR UPDATE SKIP LOCKED) UPDATE noemailer_jobs j SET state=1,attempts=j.attempts+1,token=$1 FROM candidate WHERE j.id=candidate.id RETURNING j.id,j.sender,j.recipient,j.mime,j.attempts",1,NULL,v,NULL,NULL,0);
 int result=-1;
 if(ok(r)&&PQntuples(r)==0)result=0;
 if(ok(r)&&PQntuples(r)==1){size_t n=0;unsigned char*raw=PQunescapeBytea((const unsigned char*)PQgetvalue(r,0,3),&n);
 size_t a=(size_t)PQgetlength(r,0,1),b=(size_t)PQgetlength(r,0,2);
 char*end=NULL;long attempt=strtol(PQgetvalue(r,0,4),&end,10);
 if(raw&&a<=fc&&b<=tc&&n<=mc&&PQgetlength(r,0,0)==32&&end&&!*end&&attempt>0&&attempt<=INT_MAX){
 memcpy(job,PQgetvalue(r,0,0),32);memcpy(claim,key,32);memcpy(from,PQgetvalue(r,0,1),a);memcpy(to,PQgetvalue(r,0,2),b);memcpy(mime,raw,n);lens[0]=a;lens[1]=b;lens[2]=n;lens[3]=(size_t)attempt;result=1;}
 if(raw)PQfreemem(raw);}
 PQclear(r);if(result<0||!cmd(c,"COMMIT")){cmd(c,"ROLLBACK");return -1;}return result;
}
int noemailerPgFinish(uintptr_t h,const unsigned char*job,const unsigned char*claim,int state,int code,int delay){
 PGconn*c=(PGconn*)h;char j[33],t[33],s[12],co[12],d[12];if(!c||!token(j,job)||!token(t,claim)||state<0||state>4||state==1||delay<0||delay>86400)return -1;
 snprintf(s,sizeof s,"%d",state);snprintf(co,sizeof co,"%d",code);snprintf(d,sizeof d,"%d",delay);
 const char*v[]={j,t,s,co,d};PGresult*r=PQexecParams(c,"UPDATE noemailer_jobs SET state=CASE WHEN $3::integer=0 AND attempts>=8 THEN 3 ELSE $3::integer END,code=$4::integer,due=clock_timestamp()+$5::integer*interval '1 second',token=NULL WHERE id=$1 AND token=$2 AND state=1 RETURNING id",5,NULL,v,NULL,NULL,0);
 int good=ok(r)&&PQntuples(r)==1;PQclear(r);return good?1:-1;
}
int noemailerPgRecover(uintptr_t h){PGconn*c=(PGconn*)h;if(!c)return -1;PGresult*r=PQexec(c,"UPDATE noemailer_jobs SET state=4,token=NULL WHERE state=1");int n=r&&PQresultStatus(r)==PGRES_COMMAND_OK?atoi(PQcmdTuples(r)):-1;PQclear(r);return n;}
int noemailerPgStatus(uintptr_t h,int counts[5]){PGconn*c=(PGconn*)h;if(!c||!counts)return 0;memset(counts,0,5*sizeof(int));PGresult*r=PQexec(c,"SELECT state,count(*) FROM noemailer_jobs GROUP BY state");int good=ok(r);if(good)for(int i=0;i<PQntuples(r);i++){int s=atoi(PQgetvalue(r,i,0));if(s<0||s>4){good=0;break;}counts[s]=atoi(PQgetvalue(r,i,1));}PQclear(r);return good;}
