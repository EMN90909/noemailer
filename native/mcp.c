/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* Native SQLite-backed MCP. JSON is parsed by SQLite JSON1; no Python runtime. */
#define _POSIX_C_SOURCE 200809L
#include <sqlite3.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <errno.h>
#include <ctype.h>
#include <strings.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define LIMIT 256000
#define VERSION "2025-11-25"
extern intptr_t noemailerQueueOpen(const unsigned char*,size_t);
extern int noemailerQueueClose(uintptr_t);
extern int noemailerNativeMailbox(const char*);
extern int noemailerNativeWire(const unsigned char*,size_t);
extern ptrdiff_t noemailerDkimSign(const unsigned char*,size_t,const unsigned char*,size_t,const unsigned char*,size_t,const unsigned char*,size_t,unsigned char*,size_t);

static int sql(sqlite3 *d,const char *q){return sqlite3_exec(d,q,NULL,NULL,NULL)==SQLITE_OK;}
static sqlite3_stmt *bind_sql(sqlite3*d,const char*q,int n,const char*const*v){
 sqlite3_stmt*s=NULL;
 if(sqlite3_prepare_v2(d,q,-1,&s,NULL)!=SQLITE_OK){sqlite3_finalize(s);return NULL;}
 for(int i=0;i<n;i++)if(sqlite3_bind_text(s,i+1,v[i],-1,SQLITE_TRANSIENT)!=SQLITE_OK){sqlite3_finalize(s);return NULL;}
 return s;
}
static char *query(sqlite3*d,const char*q,int n,const char*const*v){
 sqlite3_stmt*s=bind_sql(d,q,n,v);char*out=NULL;
 if(s&&sqlite3_step(s)==SQLITE_ROW&&sqlite3_column_type(s,0)!=SQLITE_NULL){
  const unsigned char*p=sqlite3_column_text(s,0);int bytes=sqlite3_column_bytes(s,0);
  if(p&&!memchr(p,0,(size_t)bytes))out=sqlite3_mprintf("%s",p);
 }
 sqlite3_finalize(s);return out;
}
static int change(sqlite3*d,const char*q,int n,const char*const*v){
 sqlite3_stmt*s=bind_sql(d,q,n,v);int ok=s&&sqlite3_step(s)==SQLITE_DONE&&sqlite3_changes(d)==1;
 sqlite3_finalize(s);return ok;
}
static int eq(const char*a,const char*b){return a&&b&&!strcmp(a,b);}
static int object(sqlite3*d,const char*j){
 const char*v[]={j};
 char*r=query(d,"SELECT CASE WHEN json_valid(?1) THEN CASE WHEN json_type(?1)='object' AND NOT EXISTS(SELECT 1 FROM json_each(?1) GROUP BY key HAVING count(*)>1) THEN 1 ELSE 0 END ELSE 0 END",1,v);
 int ok=eq(r,"1");sqlite3_free(r);return ok;
}
static char *field(sqlite3*d,const char*j,const char*p,const char*t){
 const char*v[]={j,p,t};
 return query(d,"SELECT CASE WHEN json_type(?1,?2)=?3 THEN json_extract(?1,?2) END",3,v);
}
static int size_is(sqlite3*d,const char*j,const char*n){
 const char*v[]={j};char*r=query(d,"SELECT count(*) FROM json_each(?1)",1,v);
 int ok=eq(r,n);sqlite3_free(r);return ok;
}
static int key_ok(const char*k){
 if(!k||strlen(k)<16||strlen(k)>80)return 0;
 for(const unsigned char*p=(const unsigned char*)k;*p;p++)
  if(!((*p>='A'&&*p<='Z')||(*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='_'||*p=='-'))return 0;
 return 1;
}
static int allow(const char*env,const char*address){
 const char*p=getenv(env);size_t n=strlen(address);
 if(!p)return 0;
 while(*p){const char*end=strchr(p,',');if(!end)end=p+strlen(p);
  while(p<end&&(*p==' '||*p=='\t'))p++;
  const char*tail=end;while(tail>p&&(tail[-1]==' '||tail[-1]=='\t'))tail--;
  if((size_t)(tail-p)==n&&!memcmp(p,address,n))return 1;
  p=*end?end+1:end;
 }return 0;
}
static int policy(const char*f,const char*t){
 return allow("NOEMAILER_AGENT_SENDERS",f)&&allow("NOEMAILER_AGENT_RECIPIENTS",t);
}
static int content_ok(const char*s,const char*b){
 if(!s||!b||strlen(s)>300||strlen(b)>64000)return 0;
 for(const unsigned char*p=(const unsigned char*)s;*p;p++)if(*p<32||*p>126)return 0;
 size_t col=0;
 for(const unsigned char*p=(const unsigned char*)b;*p;p++){
  if(*p=='\r'){if(p[1]!='\n')return 0;continue;}
  if(*p=='\n'){col=0;continue;}
  if((*p<32&&*p!='\t')||*p>126||++col>998)return 0;
 }return 1;
}
static char *digest(const char*data){
 unsigned char md[EVP_MAX_MD_SIZE];unsigned int n=0;char out[65];
 if(!EVP_Digest(data,strlen(data),md,&n,EVP_sha256(),NULL)||n!=32)return NULL;
 static const char h[]="0123456789abcdef";
 for(unsigned i=0;i<n;i++){out[2*i]=h[md[i]>>4];out[2*i+1]=h[md[i]&15];}out[64]=0;
 return sqlite3_mprintf("%s",out);
}
static const char schema[]="CREATE TABLE IF NOT EXISTS native_agent_drafts("
 "id TEXT PRIMARY KEY,digest TEXT NOT NULL,sender TEXT NOT NULL,recipient TEXT NOT NULL,"
 "subject TEXT NOT NULL,body TEXT NOT NULL,state TEXT NOT NULL CHECK(state IN('draft','approved','rejected','submitted')),"
 "queue_id TEXT,created INTEGER NOT NULL DEFAULT(unixepoch()));";
static char *status(sqlite3*d,const char*key){
 const char*v[]={key};
 return query(d,"SELECT json_object('draft_id',a.id,'digest',a.digest,'state',a.state,'queue_id',a.queue_id,"
 " 'delivery_state',CASE j.state WHEN 0 THEN 'pending' WHEN 1 THEN 'sending' WHEN 2 THEN 'sent' WHEN 3 THEN 'dead' WHEN 4 THEN 'uncertain' ELSE NULL END,"
 " 'delivery_record_complete',json(CASE WHEN a.queue_id IS NOT NULL AND j.id IS NULL THEN 'false' ELSE 'true' END),"
 " 'smtp_acceptance_is_not_inbox_delivery',json('true')) FROM native_agent_drafts a LEFT JOIN native_mail_jobs j ON j.id=a.queue_id WHERE a.id=?1",1,v);
}
static char *draft(sqlite3*d,const char*a,const char**err){
 char *id=field(d,a,"$.draft_id","text"),*from=field(d,a,"$.sender","text"),*to=field(d,a,"$.to[0]","text"),
 *sub=field(d,a,"$.subject","text"),*body=field(d,a,"$.text","text"),*arr=field(d,a,"$.to","array");
 char *hash=NULL,*canon=NULL,*old=NULL,*out=NULL;int tx=0;
 *err="invalid_arguments";
 if(!size_is(d,a,"5")||!key_ok(id)||!from||!to||!arr||!size_is(d,arr,"1")||
    !noemailerNativeMailbox(from)||!noemailerNativeMailbox(to)||!content_ok(sub,body))goto done;
 if(!policy(from,to)){*err="mailbox_denied";goto done;}
 const char*v[]={id,from,to,sub,body};
 canon=query(d,"SELECT json_array(?1,?2,?3,?4,?5)",5,v);
 *err="service_unavailable";
 if(!canon||!(hash=digest(canon))||!sql(d,"BEGIN IMMEDIATE"))goto done;
 tx=1;
 const char*k[]={id};old=query(d,"SELECT digest FROM native_agent_drafts WHERE id=?1",1,k);
 if(old){if(!eq(old,hash)){*err="idempotency_conflict";goto done;}}
 else{
  const char*x[]={id,hash,from,to,sub,body};
  if(!change(d,"INSERT INTO native_agent_drafts(id,digest,sender,recipient,subject,body,state)"
    " SELECT ?1,?2,?3,?4,?5,?6,'draft' WHERE (SELECT count(*) FROM native_agent_drafts)<5000",6,x)){
   *err="draft_capacity_or_storage_failure";goto done;
  }
 }
 out=status(d,id);
 if(!out||!sql(d,"COMMIT")){sqlite3_free(out);out=NULL;goto done;}
 tx=0;
done:
 if(tx)sql(d,"ROLLBACK");
 sqlite3_free(id);sqlite3_free(from);sqlite3_free(to);sqlite3_free(sub);sqlite3_free(body);
 sqlite3_free(arr);sqlite3_free(hash);sqlite3_free(canon);sqlite3_free(old);
 return out;
}
static unsigned char *mime(const char*id,const char*f,const char*t,const char*s,const char*b,size_t*n){
 char date[80];time_t now=time(NULL);struct tm tm;
 if(!gmtime_r(&now,&tm)||!strftime(date,sizeof date,"%a, %d %b %Y %H:%M:%S +0000",&tm))return NULL;
 size_t cap=2*strlen(b)+2048;
 unsigned char*p=malloc(cap);if(!p)return NULL;
 int h=snprintf((char*)p,cap,"From: %s\r\nTo: %s\r\nSubject: %s\r\nDate: %s\r\nMessage-ID: <%s@%s>\r\nMIME-Version: 1.0\r\nContent-Type: text/plain; charset=us-ascii\r\nContent-Transfer-Encoding: 7bit\r\n\r\n",f,t,s,date,id,strchr(f,'@')+1);
 if(h<0||(size_t)h>=cap){free(p);return NULL;}
 size_t z=(size_t)h;
 for(;*b;b++){if(*b=='\r')continue;if(*b=='\n')p[z++]='\r';p[z++]=(unsigned char)*b;}
 if(z<2||p[z-2]!='\r'||p[z-1]!='\n'){p[z++]='\r';p[z++]='\n';}
 *n=z;return p;
}
static int sign_if_configured(unsigned char**raw,size_t*n){
 const char*d=getenv("NOEMAILER_DKIM_DOMAIN"),*s=getenv("NOEMAILER_DKIM_SELECTOR"),*k=getenv("NOEMAILER_DKIM_KEY_FILE");
 if(!d&&!s&&!k)return 1;
 if(!d||!s||!k||!*d||!*s||!*k)return 0;
 unsigned char*pem=malloc(65537),*out=malloc(*n+2048);FILE*f=fopen(k,"rb");
 size_t pn=f&&pem?fread(pem,1,65537,f):0;
 int ok=f&&pem&&out&&pn>0&&pn<=65536&&!ferror(f);
 if(f)fclose(f);
 ptrdiff_t m=ok?noemailerDkimSign(*raw,*n,(const unsigned char*)d,strlen(d),(const unsigned char*)s,strlen(s),pem,pn,out,*n+2048):-1;
 if(pem){OPENSSL_cleanse(pem,65537);free(pem);}
 if(m<=0||(size_t)m>*n+2048||!noemailerNativeWire(out,(size_t)m)){free(out);return 0;}
 free(*raw);*raw=out;*n=(size_t)m;return 1;
}
static char *submit(sqlite3*d,const char*id,const char**err){
 const char*k[]={id};char *record=NULL,*state=NULL,*from=NULL,*to=NULL,*sub=NULL,*body=NULL,*job=NULL,*out=NULL;
 unsigned char*raw=NULL;size_t n=0;int tx=0;sqlite3_stmt*ins=NULL;
 *err="service_unavailable";
 if(!sql(d,"BEGIN IMMEDIATE"))goto done;
 tx=1;
 record=query(d,"SELECT json_object('state',state,'sender',sender,'recipient',recipient,'subject',subject,'body',body) FROM native_agent_drafts WHERE id=?1",1,k);
 if(!record){*err="not_found";goto done;}
 state=field(d,record,"$.state","text");
 if(eq(state,"submitted")){out=status(d,id);goto commit;}
 if(!eq(state,"approved")){*err="approval_required";goto done;}
 from=field(d,record,"$.sender","text");to=field(d,record,"$.recipient","text");
 sub=field(d,record,"$.subject","text");body=field(d,record,"$.body","text");
 if(!from||!to||!noemailerNativeMailbox(from)||!noemailerNativeMailbox(to)||!content_ok(sub,body))goto done;
 if(!policy(from,to)){*err="mailbox_denied";goto done;}
 raw=mime(id,from,to,sub,body,&n);
 if(!raw||!noemailerNativeWire(raw,n))goto done;
 if(!sign_if_configured(&raw,&n)){*err="signing_failed";goto done;}
 job=query(d,"SELECT lower(hex(randomblob(16)))",0,NULL);
 if(!job)goto done;
 const char*v[]={job,from,to};
 ins=bind_sql(d,"INSERT INTO native_mail_jobs(id,sender,recipient,mime,due) SELECT ?1,?2,?3,?4,unixepoch()"
 " FROM native_mail_usage WHERE singleton=1 AND jobs<10000 AND bytes<=536870912-?5",3,v);
 if(!ins||sqlite3_bind_blob(ins,4,raw,(int)n,SQLITE_TRANSIENT)!=SQLITE_OK||
    sqlite3_bind_int64(ins,5,(sqlite3_int64)n)!=SQLITE_OK||sqlite3_step(ins)!=SQLITE_DONE||sqlite3_changes(d)!=1){
  *err="queue_full_or_storage_failure";goto done;
 }
 sqlite3_finalize(ins);ins=NULL;
 const char*u[]={job,id};
 if(!change(d,"UPDATE native_agent_drafts SET state='submitted',queue_id=?1 WHERE id=?2 AND state='approved'",2,u))goto done;
 out=status(d,id);
commit:
 if(!out||!sql(d,"COMMIT")){sqlite3_free(out);out=NULL;goto done;}
 tx=0;
done:
 sqlite3_finalize(ins);
 if(tx)sql(d,"ROLLBACK");
 sqlite3_free(record);sqlite3_free(state);sqlite3_free(from);sqlite3_free(to);sqlite3_free(sub);sqlite3_free(body);sqlite3_free(job);free(raw);
 return out;
}
static const char tools[]="{\"tools\":["
 "{\"name\":\"mail_capabilities\",\"description\":\"Discover native MCP features and limitations\",\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false},\"annotations\":{\"readOnlyHint\":true}},"
 "{\"name\":\"queue_status\",\"description\":\"Aggregate native SQLite queue state; sent means SMTP acceptance\",\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false},\"annotations\":{\"readOnlyHint\":true}},"
 "{\"name\":\"agent_draft\",\"description\":\"Persist ASCII plain text draft for one allowlisted recipient; requires operator approval\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"draft_id\":{\"type\":\"string\",\"minLength\":16,\"maxLength\":80},\"sender\":{\"type\":\"string\"},\"to\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"minItems\":1,\"maxItems\":1},\"subject\":{\"type\":\"string\",\"maxLength\":300},\"text\":{\"type\":\"string\",\"maxLength\":64000}},\"required\":[\"draft_id\",\"sender\",\"to\",\"subject\",\"text\"],\"additionalProperties\":false},\"annotations\":{\"idempotentHint\":true,\"destructiveHint\":false}},"
 "{\"name\":\"agent_status\",\"description\":\"Inspect durable draft and delivery state; never automatically resend uncertain mail\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"draft_id\":{\"type\":\"string\"}},\"required\":[\"draft_id\"],\"additionalProperties\":false},\"annotations\":{\"readOnlyHint\":true}},"
 "{\"name\":\"agent_submit\",\"description\":\"Atomically enqueue an operator-approved immutable draft once\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"draft_id\":{\"type\":\"string\"}},\"required\":[\"draft_id\"],\"additionalProperties\":false},\"annotations\":{\"idempotentHint\":true,\"destructiveHint\":false}}]}";
static char *call(sqlite3*d,const char*name,const char*a,const char**err){
 *err="invalid_arguments";
 if(!object(d,a))return NULL;
 if(eq(name,"agent_draft"))return draft(d,a,err);
 if(eq(name,"agent_status")||eq(name,"agent_submit")){
  char*k=field(d,a,"$.draft_id","text"),*r=NULL;
  if(key_ok(k)&&size_is(d,a,"1")){
   if(eq(name,"agent_submit"))r=submit(d,k,err);
   else{*err="not_found";r=status(d,k);}
  }
  sqlite3_free(k);return r;
 }
 if(!size_is(d,a,"0"))return NULL;
 if(eq(name,"mail_capabilities"))return sqlite3_mprintf("{\"runtime\":\"native\",\"queue\":\"sqlite\",\"agent_workflow\":true,\"operator_approval_required\":true,\"max_recipients\":1,\"inference\":false,\"inbox_tools\":false}");
 if(eq(name,"queue_status")){
  *err="service_unavailable";
  return query(d,"SELECT json_object('pending',coalesce(sum(state=0),0),'sending',coalesce(sum(state=1),0),'sent',coalesce(sum(state=2),0),'dead',coalesce(sum(state=3),0),'uncertain',coalesce(sum(state=4),0)) FROM native_mail_jobs",0,NULL);
 }
 *err="unknown_tool";return NULL;
}
static char *rpc_error(const char*id,int code,const char*message){
 return sqlite3_mprintf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":\"%s\"}}",id?id:"null",code,message);
}
static char *rpc_result(const char*id,const char*value){
 return sqlite3_mprintf("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}",id,value);
}
/* HTTP transport is stateless; stdio requires initialize + initialized. */
static char *dispatch(sqlite3*d,const char*j,int*ready,int http){
 if(strstr(j,"\\u0000")||!object(d,j))return rpc_error(NULL,-32600,"Invalid request");
 const char*v[]={j};char*id=query(d,"SELECT CASE WHEN json_type(?1,'$.id') IN ('text','integer') THEN json_quote(json_extract(?1,'$.id')) END",1,v);
 char*has=query(d,"SELECT json_type(?1,'$.id')",1,v);
 char*method=field(d,j,"$.method","text"),*version=field(d,j,"$.jsonrpc","text"),
 *params=field(d,j,"$.params","object"),*out=NULL;
 if(!eq(version,"2.0")||!method||(has&&!id)){out=rpc_error(NULL,-32600,"Invalid request");goto done;}
 if(!id){if(eq(method,"notifications/initialized")&&*ready==1)*ready=2;goto done;}
 if(eq(method,"initialize")){
  if(!http&&*ready){out=rpc_error(id,-32600,"Already initialized");goto done;}
  *ready=1;
  out=rpc_result(id,"{\"protocolVersion\":\"" VERSION "\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"NoeMailer-native\",\"version\":\"0.4.0-preview\"}}");
 }else if(eq(method,"ping"))out=rpc_result(id,"{}");
 else if(!http&&*ready!=2)out=rpc_error(id,-32002,"Server not initialized");
 else if(eq(method,"tools/list"))out=rpc_result(id,tools);
 else if(eq(method,"tools/call")){
  if(!params||!object(d,params)){out=rpc_error(id,-32602,"Invalid params");goto done;}
  char*name=field(d,params,"$.name","text"),*args=field(d,params,"$.arguments","object");
  const char*pv[]={params};char*argtype=query(d,"SELECT json_type(?1,'$.arguments')",1,pv);
  if(!name||(argtype&&!args)){out=rpc_error(id,-32602,"Invalid params");}
  else{
   const char*err=NULL;char*r=call(d,name,args?args:"{}",&err);
   if(r){const char*x[]={r};char*wrapped=query(d,"SELECT json_object('content',json_array(json_object('type','text','text',?1)),'structuredContent',json(?1))",1,x);
    if(wrapped){out=rpc_result(id,wrapped);sqlite3_free(wrapped);}sqlite3_free(r);
   }else if(eq(err,"unknown_tool"))out=rpc_error(id,-32602,"Unknown tool");
   else{const char*x[]={err?err:"service_unavailable"};char*wrapped=query(d,"SELECT json_object('isError',json('true'),'content',json_array(json_object('type','text','text',?1)),'structuredContent',json_object('code',?1))",1,x);
    if(wrapped){out=rpc_result(id,wrapped);sqlite3_free(wrapped);}
   }
  }
  sqlite3_free(name);sqlite3_free(args);sqlite3_free(argtype);
 }else out=rpc_error(id,-32601,"Method not found");
 if(!out)out=rpc_error(id,-32603,"Internal error");
done:
 sqlite3_free(id);sqlite3_free(has);sqlite3_free(method);sqlite3_free(version);sqlite3_free(params);return out;
}
static int stdio_run(sqlite3*d){
 char*line=malloc(LIMIT+1);if(!line)return 1;int ready=0,rc=0;
 for(;;){size_t n=0;int c;
  while((c=fgetc(stdin))!=EOF&&c!='\n'){if(!c||n==LIMIT){rc=1;goto done;}line[n++]=(char)c;}
  if(c==EOF){if(n)rc=1;break;}
  line[n]=0;char*r=dispatch(d,line,&ready,0);
  if(r){if(puts(r)==EOF||fflush(stdout)){sqlite3_free(r);rc=1;break;}sqlite3_free(r);}
 }
done:free(line);return rc;
}
static int64_t monotonic_ms(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
static int write_all(int fd,const char*p,size_t n){
 while(n){ssize_t z=send(fd,p,n,0);if(z<=0)return 0;p+=z;n-=(size_t)z;}return 1;
}
static void response(int fd,int code,const char*reason,const char*body){
 char hdr[512];size_t n=body?strlen(body):0;
 int k=snprintf(hdr,sizeof hdr,"HTTP/1.1 %d %s\r\nConnection: close\r\nCache-Control: no-store\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n%s\r\n",code,reason,n,code==405?"Allow: POST\r\n":"");
 if(k>0&&(size_t)k<sizeof hdr&&write_all(fd,hdr,(size_t)k)&&n)write_all(fd,body,n);
}
static int host_ok(const char*host){
 if(!host)return 0;
 if(eq(host,getenv("NOEMAILER_MCP_HOST"))||eq(host,"localhost")||eq(host,"127.0.0.1"))return 1;
 if(strncmp(host,"localhost:",10)&&strncmp(host,"127.0.0.1:",10))return 0;
 const char*p=host+10;if(!*p)return 0;unsigned port=0;
 for(;*p;p++){if(*p<'0'||*p>'9'||port>6553)return 0;port=port*10+(unsigned)(*p-'0');}
 return port>0&&port<=65535;
}
static void http_one(sqlite3*d,int fd,const char*secret){
 struct timeval tv={2,0};
 setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof tv);
 char h[16385];size_t n=0;int64_t deadline=monotonic_ms()+10000;
 while(n<sizeof h-1){
  if(monotonic_ms()>deadline)return;
  ssize_t z=recv(fd,h+n,1,0);if(z!=1||!h[n])return;n++;
  if(n>=4&&!memcmp(h+n-4,"\r\n\r\n",4))break;
 }
 if(n<4||memcmp(h+n-4,"\r\n\r\n",4)){response(fd,431,"Headers too large",NULL);return;}
 h[n]=0;char*line=strstr(h,"\r\n");if(!line)return;*line=0;
 int post=eq(h,"POST /mcp HTTP/1.1")||eq(h,"POST /mcp HTTP/1.0");
 int other=eq(h,"GET /mcp HTTP/1.1")||eq(h,"DELETE /mcp HTTP/1.1")||eq(h,"GET /mcp HTTP/1.0")||eq(h,"DELETE /mcp HTTP/1.0");
 if(!post&&!other){response(fd,404,"Not Found",NULL);return;}
 char*auth=NULL,*origin=NULL,*length=NULL,*type=NULL,*accept=NULL,*version=NULL,*host=NULL;
 for(char*p=line+2;*p;){
  char*end=strstr(p,"\r\n");if(!end)return;if(end==p)break;*end=0;
  char*colon=strchr(p,':');if(!colon){response(fd,400,"Bad Request",NULL);return;}*colon=0;
  char*value=colon+1;while(*value==' '||*value=='\t')value++;
  char*tail=value+strlen(value);while(tail>value&&(tail[-1]==' '||tail[-1]=='\t'))*--tail=0;
  char**slot=NULL;
  if(!strcasecmp(p,"Authorization"))slot=&auth;else if(!strcasecmp(p,"Origin"))slot=&origin;
  else if(!strcasecmp(p,"Content-Length"))slot=&length;else if(!strcasecmp(p,"Content-Type"))slot=&type;
  else if(!strcasecmp(p,"Accept"))slot=&accept;else if(!strcasecmp(p,"MCP-Protocol-Version"))slot=&version;
  else if(!strcasecmp(p,"Host"))slot=&host;
  else if(!strcasecmp(p,"Transfer-Encoding")||!strcasecmp(p,"Mcp-Session-Id")){response(fd,400,"Bad Request",NULL);return;}
  if(slot){if(*slot){response(fd,400,"Bad Request",NULL);return;}*slot=value;}
  p=end+2;
 }
 if(!host_ok(host)){response(fd,403,"Forbidden",NULL);return;}
 if(origin&&!eq(origin,getenv("NOEMAILER_MCP_ORIGIN"))){response(fd,403,"Forbidden",NULL);return;}
 if(!auth||strncmp(auth,"Bearer ",7)||strlen(auth+7)!=strlen(secret)||CRYPTO_memcmp(auth+7,secret,strlen(secret))){
  response(fd,401,"Unauthorized",NULL);return;
 }
 if(other){response(fd,405,"Method Not Allowed",NULL);return;}
 if(version&&!eq(version,VERSION)){response(fd,400,"Bad Request",NULL);return;}
 if(!type||(!eq(type,"application/json")&&!eq(type,"application/json; charset=utf-8"))){response(fd,415,"Unsupported Media Type",NULL);return;}
 if(!accept||!strstr(accept,"application/json")||!strstr(accept,"text/event-stream")){response(fd,406,"Not Acceptable",NULL);return;}
 if(!length||!*length){response(fd,411,"Length Required",NULL);return;}
 size_t count=0;
 for(const unsigned char*p=(const unsigned char*)length;*p;p++){
  if(*p<'0'||*p>'9'||count>LIMIT/10){response(fd,413,"Payload Too Large",NULL);return;}
  count=count*10+(*p-'0');
 }
 if(!count||count>LIMIT){response(fd,413,"Payload Too Large",NULL);return;}
 char*b=malloc(count+1);if(!b){response(fd,503,"Unavailable",NULL);return;}
 size_t off=0;
 while(off<count&&monotonic_ms()<=deadline){ssize_t z=recv(fd,b+off,count-off,0);if(z<=0)break;off+=(size_t)z;}
 if(off!=count||memchr(b,0,count)){free(b);response(fd,400,"Bad Request",NULL);return;}
 b[count]=0;int ready=0;char*r=dispatch(d,b,&ready,1);free(b);
 response(fd,r?200:202,r?"OK":"Accepted",r);sqlite3_free(r);
}
static int http_run(sqlite3*d,const char*port,volatile sig_atomic_t*stop){
 char*end=NULL;long p=strtol(port,&end,10);const char*token=getenv("NOEMAILER_MCP_TOKEN");
 if(!*port||!end||*end||p<1||p>65535||!token||strlen(token)<32||strlen(token)>256)return 2;
 for(const unsigned char*t=(const unsigned char*)token;*t;t++)if(*t<33||*t>126)return 2;
 int fd=socket(AF_INET,SOCK_STREAM,0);if(fd<0)return 1;
 int yes=1;setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
 struct sockaddr_in a={0};a.sin_family=AF_INET;a.sin_port=htons((uint16_t)p);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
 if(bind(fd,(struct sockaddr*)&a,sizeof a)||listen(fd,32)){close(fd);return 1;}
 while(!*stop){struct pollfd f={fd,POLLIN,0};int r=poll(&f,1,500);if(r<0){if(errno==EINTR)continue;close(fd);return 1;}
  if(r>0&&(f.revents&POLLIN)){int c=accept(fd,NULL,NULL);if(c>=0){http_one(d,c,token);close(c);}}
 }
 close(fd);return 0;
}
static int operate(sqlite3*d,int argc,char**argv){
 if(argc<5||!key_ok(argv[4]))return 2;
 const char*k[]={argv[4]};char*r=NULL;
 if(argc==5&&eq(argv[3],"review")){
  r=query(d,"SELECT json_object('draft_id',id,'digest',digest,'state',state,'sender',sender,'recipient',recipient,'subject',subject,'text',body) FROM native_agent_drafts WHERE id=?1",1,k);
 }else if(argc==6&&(eq(argv[3],"approve")||eq(argv[3],"reject"))){
  const char*v[]={argv[4],argv[5]};
  if(!sql(d,"BEGIN IMMEDIATE"))return 1;
  char*f=query(d,"SELECT sender FROM native_agent_drafts WHERE id=?1",1,k),*t=query(d,"SELECT recipient FROM native_agent_drafts WHERE id=?1",1,k);
  int ok=f&&t&&(!eq(argv[3],"approve")||policy(f,t));
  sqlite3_free(f);sqlite3_free(t);
  if(ok)ok=change(d,eq(argv[3],"approve")?
   "UPDATE native_agent_drafts SET state='approved' WHERE id=?1 AND digest=?2 AND state='draft'":
   "UPDATE native_agent_drafts SET state='rejected' WHERE id=?1 AND digest=?2 AND state IN('draft','approved')",2,v);
  if(ok)r=status(d,argv[4]);
  if(!r||!sql(d,"COMMIT")){sqlite3_free(r);sql(d,"ROLLBACK");return 1;}
 }else return 2;
 if(!r)return 1;
 puts(r);sqlite3_free(r);return 0;
}
int noemailerMcpRun(int argc,char**argv,volatile sig_atomic_t*stop){
 const char*backend=getenv("NOEMAILER_QUEUE_BACKEND");
 if(argc<3||(backend&&strcmp(backend,"sqlite"))){fprintf(stderr,"native MCP requires SQLite\n");return 2;}
 if(!*argv[2]||eq(argv[2],":memory:"))return 2;
 /* Refuse reference schemas before initializing native tables. */
 if(access(argv[2],F_OK)==0){
  sqlite3*check=NULL;
  if(sqlite3_open_v2(argv[2],&check,SQLITE_OPEN_READONLY,NULL)!=SQLITE_OK){sqlite3_close(check);return 1;}
  char*foreign=query(check,"SELECT count(*) FROM sqlite_master WHERE type='table' AND name IN('messages','jobs','agent_drafts')",0,NULL);
  int compatible=eq(foreign,"0");sqlite3_free(foreign);sqlite3_close(check);
  if(!compatible){fprintf(stderr,"incompatible native queue database\n");return 2;}
 }
 intptr_t h=noemailerQueueOpen((const unsigned char*)argv[2],strlen(argv[2]));if(h<0)return 1;
 sqlite3*d=(sqlite3*)h;
 int rc=1;
 if(sql(d,schema)){
  if(argc==3&&eq(argv[1],"mcp-stdio")){signal(SIGTERM,SIG_DFL);signal(SIGINT,SIG_DFL);rc=stdio_run(d);}
  else if(argc==4&&eq(argv[1],"mcp-http"))rc=http_run(d,argv[3],stop);
  else if(eq(argv[1],"mcp-operator"))rc=operate(d,argc,argv);
  else rc=2;
 }
 noemailerQueueClose((uintptr_t)h);return rc;
}
