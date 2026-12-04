/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef NOEMAILER_DMARC_H
#define NOEMAILER_DMARC_H
typedef struct { char p[12],sp[12],np[12]; char aspf,adkim,psd; } MailDmarcRecord;
typedef struct { char org[254],policy_domain[254]; MailDmarcRecord policy; } MailDmarcWalk;
/* 1 valid, 0 absent/discarded, -1 transient. */
typedef int (*MailDmarcLookup)(const char*,MailDmarcRecord*,void*);
int mail_dmarc_parse(const char*,MailDmarcRecord*);
int mail_dmarc_walk(const char*,MailDmarcLookup,void*,MailDmarcWalk*);
int mail_dmarc_dns(const char*,MailDmarcRecord*,void*);
int mail_dmarc_domain(const char*);
#endif
