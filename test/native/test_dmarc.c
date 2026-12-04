/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#include "dmarc.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
typedef struct {int calls,mode;} Fixture;
static int lookup(const char *domain,MailDmarcRecord *out,void *ctx){
 Fixture*f=ctx;f->calls++;
 if(f->mode==1)return -1;
 if(!strcmp(domain,"mail.example.com"))return mail_dmarc_parse("v=DMARC1; p=quarantine; adkim=s",out);
 if(!strcmp(domain,"example.com"))return mail_dmarc_parse("v=DMARC1; p=reject; psd=n",out);
 if(!strcmp(domain,"bank.example"))return mail_dmarc_parse("v=DMARC1; p=reject; psd=y",out);
 if(!strcmp(domain,"giant.bank.example"))return mail_dmarc_parse("v=DMARC1; p=none",out);
 return 0;
}
int main(void){MailDmarcRecord r;MailDmarcWalk w;Fixture f={0};
 assert(mail_dmarc_parse("v=DMARC1; p=reject; aspf=s; sp=quarantine",&r)&&r.aspf=='s'&&!strcmp(r.sp,"quarantine"));
 assert(!mail_dmarc_parse("v=DMARC1; p=reject; p=none",&r));
 assert(!mail_dmarc_domain("a..example.com"));
 assert(mail_dmarc_walk("mail.example.com",lookup,&f,&w)==1&&!strcmp(w.org,"example.com")&&!strcmp(w.policy_domain,"mail.example.com"));
 f.calls=0;assert(mail_dmarc_walk("a.b.c.d.e.f.g.h.i.example.com",lookup,&f,&w)==1&&f.calls<=8&&!strcmp(w.org,"example.com"));
 f.calls=0;assert(mail_dmarc_walk("mail.giant.bank.example",lookup,&f,&w)==1&&!strcmp(w.org,"giant.bank.example")&&!strcmp(w.policy_domain,"giant.bank.example"));
 f.mode=1;assert(mail_dmarc_walk("example.com",lookup,&f,&w)==-1);
 puts("DMARC parser and DNS tree-walk fixtures: PASS");return 0;
}
