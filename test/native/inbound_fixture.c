#include <stddef.h>
#include <stdio.h>
#include <sys/stat.h>
int noemailerInboundRun(const char*,const char*,const char*,const char*,const char*,const char*,int,int);
int noemailerAuthEvaluate(const unsigned char*raw,size_t n,const char*ip,const char*sender,const char*helo,char*out,size_t cap){(void)raw;(void)n;(void)ip;(void)sender;(void)helo;(void)out;(void)cap;return 0;}
int main(int argc,char **argv){if(argc!=5)return 2;umask(077);return noemailerInboundRun(argv[1],"inbox@example.test","127.0.0.1",argv[2],argv[3],argv[4],1,0);}
