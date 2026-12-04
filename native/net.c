/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <sys/socket.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
typedef struct { int fd; SSL_CTX *ctx; SSL *ssl; int timeout; int upgrading; } Session;
static int64_t now(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return -1;return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
static int waitfd(int fd,short events,int64_t deadline){for(;;){int64_t left=deadline-now();if(left<=0)return 0;struct pollfd p={fd,events,0};int n=poll(&p,1,left>INT_MAX?INT_MAX:(int)left);if(n>0)return !!(p.revents&(events|POLLERR|POLLHUP));if(n==0||errno!=EINTR)return 0;}}
static int text(char *out,size_t cap,const unsigned char *p,size_t n){if(!p||!n||n>=cap||memchr(p,0,n))return 0;memcpy(out,p,n);out[n]=0;return 1;}
static int nonblock(int fd){int f=fcntl(fd,F_GETFL,0);return f>=0&&fcntl(fd,F_SETFL,f|O_NONBLOCK)==0&&fcntl(fd,F_SETFD,FD_CLOEXEC)==0;}
static void destroy(Session *s){if(!s)return;if(s->ssl)SSL_free(s->ssl);if(s->ctx)SSL_CTX_free(s->ctx);if(s->fd>=0)close(s->fd);free(s);}
intptr_t noemailerNetConnect(const unsigned char *host,size_t hn,unsigned port,int timeout){char h[254],service[6];if(!text(h,sizeof h,host,hn)||!port||port>65535||timeout<1||timeout>300000)return -1;snprintf(service,sizeof service,"%u",port);struct addrinfo hints={0},*list=0;hints.ai_socktype=SOCK_STREAM;hints.ai_family=AF_UNSPEC;if(getaddrinfo(h,service,&hints,&list))return -1;int fd=-1;int64_t deadline=now()+timeout;for(struct addrinfo *a=list;a&&now()<deadline;a=a->ai_next){fd=socket(a->ai_family,a->ai_socktype,a->ai_protocol);if(fd<0)continue;if(nonblock(fd)){if(connect(fd,a->ai_addr,a->ai_addrlen)==0)break;if(errno==EINPROGRESS&&waitfd(fd,POLLOUT,deadline)){int err=0;socklen_t l=sizeof err;if(!getsockopt(fd,SOL_SOCKET,SO_ERROR,&err,&l)&&!err)break;}}close(fd);fd=-1;}freeaddrinfo(list);if(fd<0)return -1;Session *s=calloc(1,sizeof *s);if(!s){close(fd);return -1;}s->fd=fd;s->timeout=timeout;return (intptr_t)s;}
/* On upgrade failure, caller must close the handle; plaintext I/O is disabled. */
int noemailerNetStartTLS(uintptr_t handle,const unsigned char *host,size_t hn){Session *s=(Session*)handle;char h[254];if(!s||s->upgrading||!text(h,sizeof h,host,hn))return 0;s->upgrading=1;s->ctx=SSL_CTX_new(TLS_client_method());if(!s->ctx)return 0;if(!SSL_CTX_set_min_proto_version(s->ctx,TLS1_2_VERSION)||!SSL_CTX_set_default_verify_paths(s->ctx))return 0;SSL_CTX_set_verify(s->ctx,SSL_VERIFY_PEER,NULL);s->ssl=SSL_new(s->ctx);if(!s->ssl||!SSL_set_fd(s->ssl,s->fd))return 0;unsigned char address[16];if(inet_pton(AF_INET,h,address)==1||inet_pton(AF_INET6,h,address)==1){if(!X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(s->ssl),h))return 0;}else if(!SSL_set_tlsext_host_name(s->ssl,h)||!SSL_set1_host(s->ssl,h))return 0;int64_t deadline=now()+s->timeout;for(;;){int rc=SSL_connect(s->ssl);if(rc==1)return SSL_get_verify_result(s->ssl)==X509_V_OK;int e=SSL_get_error(s->ssl,rc);if(e!=SSL_ERROR_WANT_READ&&e!=SSL_ERROR_WANT_WRITE)return 0;if(!waitfd(s->fd,e==SSL_ERROR_WANT_READ?POLLIN:POLLOUT,deadline))return 0;}}
static ptrdiff_t io(Session*s,unsigned char *data,size_t n,int writing){if(!s||!data||!n||n>INT_MAX)return -1;int64_t deadline=now()+s->timeout;if(s->upgrading&&(!s->ssl||!SSL_is_init_finished(s->ssl)||SSL_get_verify_result(s->ssl)!=X509_V_OK))return -1;for(;;){if(s->ssl){int k=writing?SSL_write(s->ssl,data,(int)n):SSL_read(s->ssl,data,(int)n);if(k>0)return k;int e=SSL_get_error(s->ssl,k);if(e==SSL_ERROR_ZERO_RETURN)return 0;if(e!=SSL_ERROR_WANT_READ&&e!=SSL_ERROR_WANT_WRITE)return -1;if(!waitfd(s->fd,e==SSL_ERROR_WANT_READ?POLLIN:POLLOUT,deadline))return -1;}else{ssize_t k=writing?send(s->fd,data,n,MSG_NOSIGNAL):recv(s->fd,data,n,0);if(k>=0)return k;if(errno==EINTR)continue;if(errno!=EAGAIN&&errno!=EWOULDBLOCK)return -1;if(!waitfd(s->fd,writing?POLLOUT:POLLIN,deadline))return -1;}}}
ptrdiff_t noemailerNetRead(uintptr_t h,unsigned char *data,size_t n){return io((Session*)h,data,n,0);}
ptrdiff_t noemailerNetWrite(uintptr_t h,unsigned char *data,size_t n){return io((Session*)h,data,n,1);}
int noemailerNetVerified(uintptr_t h){Session*s=(Session*)h;return s&&s->ssl&&SSL_is_init_finished(s->ssl)&&SSL_get_verify_result(s->ssl)==X509_V_OK;}
void noemailerNetClose(uintptr_t h){destroy((Session*)h);}
