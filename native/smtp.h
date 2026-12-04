/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#ifndef NOEMAILER_SMTP_H
#define NOEMAILER_SMTP_H
#include <stdint.h>
#include <stddef.h>
/* 250 accepted; 4xx/5xx server rejection; -1 invalid configuration;
 * -2 connection/protocol failure before DATA terminator; -3 uncertain
 * acknowledgement (never blindly retry); -4 TLS/auth policy failure.
 * mode: 0 verified STARTTLS, 1 verified implicit TLS.
 * MIME must be 7-bit RFC5322 bytes with CRLF, not dot-stuffed.
 * One envelope recipient per transaction. */
int noemailerSmtpNativeVersion(void);
int noemailerSmtpSubmit(const uint8_t*,size_t,unsigned,int,int,
    const uint8_t*,size_t,const uint8_t*,size_t,const uint8_t*,size_t,
    const uint8_t*,size_t,const uint8_t*,size_t);
int noemailerSmtpServe(unsigned port,const char* recipient,const char* db,
    const char* cert,const char* key,int implicit,unsigned workers);
int noemailerSmtpMailbox(const uint8_t*,size_t,int allow_empty);
int noemailerSmtpValidateMessage(const uint8_t*,size_t);
#endif
