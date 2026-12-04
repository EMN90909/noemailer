/* SPDX-License-Identifier: MIT OR Apache-2.0 */
#include "noesql_queue.c"
#include <assert.h>
int main(void){
 char directory[]="/tmp/noemailer-spool-XXXXXX";assert(mkdtemp(directory));
 Queue q={0};q.dir=open(directory,O_RDONLY|O_DIRECTORY|O_CLOEXEC);assert(q.dir>=0&&private_fd(q.dir,1));
 const unsigned char a[]="sender@example.test",b[]="inbox@example.test",m[]="From: sender@example.test\r\n\r\nbody\r\n";
 const char id[]="0123456789abcdef0123456789abcdef";
 assert(countfiles(&q)==0);assert(store(&q,id,a,sizeof a-1,b,sizeof b-1,m,sizeof m-1));assert(countfiles(&q)==1);
 assert(!store(&q,id,a,sizeof a-1,b,sizeof b-1,m,sizeof m-1));
 unsigned char aa[254],bb[254],mm[1024];size_t lengths[4];
 assert(load(&q,id,aa,sizeof aa,bb,sizeof bb,mm,sizeof mm,lengths));assert(lengths[0]==sizeof a-1&&lengths[1]==sizeof b-1&&lengths[2]==sizeof m-1&&!memcmp(aa,a,lengths[0])&&!memcmp(bb,b,lengths[1])&&!memcmp(mm,m,lengths[2]));
 int fd=openat(q.dir,id,O_WRONLY|O_NOFOLLOW);assert(fd>=0);assert(write(fd,"X",1)==1);assert(close(fd)==0);assert(!load(&q,id,aa,sizeof aa,bb,sizeof bb,mm,sizeof mm,lengths));
 assert(unlinkat(q.dir,id,0)==0);assert(close(q.dir)==0);assert(rmdir(directory)==0);
 puts("NoeSQL spool: exclusive publication, exact reload and checksum rejection PASS");return 0;
}
