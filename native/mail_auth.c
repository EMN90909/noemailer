/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#define _DEFAULT_SOURCE
#include <stddef.h>
#include <stdio.h>
/* Provider disabled at compile time unless verified SPF/DKIM dependencies are installed. */
#ifndef NOEMAILER_MAIL_AUTH
int noemailerAuthEvaluate(const unsigned char*raw,size_t n,const char*ip,const char*sender,const char*helo,char*out,size_t cap){
 (void)raw;(void)n;(void)ip;(void)sender;(void)helo;snprintf(out,cap,"spf=unavailable; dkim=unavailable; dmarc=unavailable");return 0;
}
int noemailerAuthAvailable(void){return 0;}
#else
#include "mail_auth_provider.h"
#endif
