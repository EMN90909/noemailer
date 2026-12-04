/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef NOEMAILER_SMTP_H
#define NOEMAILER_SMTP_H
#include <stdint.h>
#include <stddef.h>
/* 250 accepted; 4xx/5xx server rejection; -1 invalid configuration;
 * -2 connection/protocol failure before DATA terminator; -3 uncertain
 * acknowledgement (never blindly retry); -4 TLS/auth policy failure.
 * mode: 0 verified STARTTLS, 1 verified implicit TLS.
 * MIME must be ASCII or valid UTF-8 RFC5322 bytes with CRLF, not dot-stuffed.
 * One envelope recipient per transaction. */
int noemailerSmtpNativeVersion(void);
int noemailerSmtpSubmit(const uint8_t*,size_t,unsigned,int,int,
    const uint8_t*,size_t,const uint8_t*,size_t,const uint8_t*,size_t,
    const uint8_t*,size_t,const uint8_t*,size_t);
int noemailerSmtpServe(unsigned port,const char* recipient,const char* db,
    const char* cert,const char* key,int implicit,unsigned workers);
int noemailerSmtpMailbox(const uint8_t*,size_t,int allow_empty);
int noemailerSmtpValidateMessage(const uint8_t*,size_t);
/* UTF-8 local parts supported; domain must be ASCII/A-label. */
int noemailerSmtpUtf8(const uint8_t*,size_t);
int noemailerSmtpHas8bit(const uint8_t*,size_t);
typedef struct NoemailerSmtpPool NoemailerSmtpPool;
/* auth=0 automatic PLAIN/LOGIN, 1 PLAIN, 2 LOGIN, 3 XOAUTH2.
 * Capacity 1..16; -5 means all slots busy. No internal automatic resend.
 * Stop and join all callers before close. */
NoemailerSmtpPool* noemailerSmtpPoolOpen(const uint8_t*,size_t,unsigned,int,int,
    const uint8_t*,size_t,const uint8_t*,size_t,int,unsigned,unsigned);
int noemailerSmtpPoolSend(NoemailerSmtpPool*,const uint8_t*,size_t,const uint8_t*,size_t,const uint8_t*,size_t);
void noemailerSmtpPoolClose(NoemailerSmtpPool*);
int noemailerSmtpServeMX(unsigned,const char*,const char*,const char*,const char*,const char*,unsigned);
uintptr_t noemailerSmtpPoolOpenABI(const uint8_t*,size_t,unsigned,int,int,const uint8_t*,size_t,const uint8_t*,size_t,int,unsigned,unsigned);
int noemailerSmtpPoolSendABI(uintptr_t,const uint8_t*,size_t,const uint8_t*,size_t,const uint8_t*,size_t);
void noemailerSmtpPoolCloseABI(uintptr_t);
#endif
