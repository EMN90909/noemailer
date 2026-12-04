/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#include "smtp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/stat.h>
static unsigned portnum(const char* p) {
    if(!p||!*p||strspn(p,"0123456789")!=strlen(p))return 0;
    unsigned long n=strtoul(p,0,10);return n>0&&n<=65535?(unsigned)n:0;
}
static const uint8_t* bytes(const char* p){return (const uint8_t*)p;}
static int mode(const char* p){return !strcmp(p,"starttls")?0:!strcmp(p,"implicit")?1:-1;}
int main(int argc,char** argv) {
    signal(SIGPIPE,SIG_IGN);
    umask(0077);
    if(argc==8&&!strcmp(argv[1],"send")) {
        const char* user=getenv("NOEMAILER_SMTP_USER"),*pass=getenv("NOEMAILER_SMTP_PASSWORD");
        if(!user)user="";
        if(!pass)pass="";
        FILE* file=fopen(argv[7],"rb");
        if(!file){perror("message");return 1;}
        size_t cap=25u*1024u*1024u+1;
        uint8_t* data=malloc(cap);
        if(!data){fclose(file);return 1;}
        size_t n=fread(data,1,cap,file);
        int bad=ferror(file);fclose(file);
        if(bad||n==cap){free(data);fprintf(stderr,"message too large or unreadable\n");return 1;}
        int result=noemailerSmtpSubmit(bytes(argv[2]),strlen(argv[2]),portnum(argv[3]),30000,mode(argv[4]),
            bytes(user),strlen(user),bytes(pass),strlen(pass),bytes(argv[5]),strlen(argv[5]),
            bytes(argv[6]),strlen(argv[6]),data,n);
        free(data);
        printf("SMTP result: %d\n",result);
        return result==250?0:result==-3?3:1;
    }
    if(argc==8&&!strcmp(argv[1],"serve")&&mode(argv[7])>=0)
        return noemailerSmtpServe(portnum(argv[2]),argv[3],argv[4],argv[5],argv[6],mode(argv[7]),8);
    fprintf(stderr,"Usage:\n  noemailer-smtp send HOST PORT starttls|implicit FROM TO MESSAGE.eml\n  noemailer-smtp serve PORT LOCAL_RECIPIENT INBOX.db CERT.pem KEY.pem starttls|implicit\n");
    return 2;
}
