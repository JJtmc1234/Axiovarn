// SPDX-License-Identifier: MIT
/* Reference test for kernel/lib/string.c (L06-W08). Compares ax_* against REAL libc.
 * Build string.c as its OWN object with rename.h force-included; build THIS file WITHOUT it.
 * Run under ASan+UBSan. See run-ref.sh. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void *ax_memcpy(void *, const void *, size_t);
void *ax_memmove(void *, const void *, size_t);
void *ax_memset(void *, int, size_t);
int ax_memcmp(const void *, const void *, size_t);
size_t ax_strlen(const char *);
size_t ax_strnlen(const char *, size_t);
int ax_strcmp(const char *, const char *);
int ax_strncmp(const char *, const char *, size_t);
char *ax_strchr(const char *, int);
static int fails;
#define CK(c) do{ if(!(c)){ fails++; if(fails<15) printf("FAIL line %d: %s\n",__LINE__,#c);} }while(0)
static int sgn(int x){ return (x>0)-(x<0); }
int main(void){
  /* memmove vs libc: every n 0..64, src/dst offsets 0..100 in a 192 byte arena */
  for (size_t n=0;n<=64;n++) for (int so=0;so<=100;so++) for (int d=0; d<=100; d++){
    unsigned char *a=malloc(192), *r=malloc(192);
    for(int i=0;i<192;i++) a[i]=r[i]=(unsigned char)(i*7+3);
    ax_memmove(a+d,a+so,n); memmove(r+d,r+so,n);
    CK(memcmp(a,r,192)==0); free(a); free(r);
  }
  /* n=0 with NULL must not touch memory */
  CK(ax_memmove(NULL,NULL,0)==NULL); CK(ax_memcpy(NULL,NULL,0)==NULL); CK(ax_memset(NULL,1,0)==NULL);
  CK(ax_memcmp(NULL,NULL,0)==0); CK(ax_strncmp(NULL,NULL,0)==0); CK(ax_strnlen(NULL,0)==0);
  /* exact-size buffers: ASan flags any out-of-bounds access; unterminated strnlen/strncmp */
  for (size_t n=0;n<=33;n++){ char *p=malloc(n?n:1), *q=malloc(n?n:1);
    ax_memset(p,0xAB,n); ax_memcpy(q,p,n); CK(ax_memcmp(p,q,n)==0);
    for(size_t i=0;i<n;i++) CK((unsigned char)q[i]==0xAB);
    CK(ax_strnlen(p,n)==n); CK(ax_strncmp(p,q,n)==0);
    free(p); free(q);}
  /* random vs libc on strings with high bytes */
  srand(1);
  for (int it=0; it<100000; it++){
    char s[40], t[40]; for(int i=0;i<40;i++){ s[i]=rand()%4?rand()%256:'a'+rand()%3; t[i]=rand()%2?s[i]:rand()%256; }
    s[39]=t[39]=0; s[rand()%39]=rand()%2?0:s[0]; t[rand()%39]=rand()%2?0:t[0];
    size_t m=rand()%45; int ch=rand()%300-20;
    CK(ax_strlen(s)==strlen(s));
    CK(ax_strnlen(s,m)==strnlen(s,m));
    CK(sgn(ax_strcmp(s,t))==sgn(strcmp(s,t)));
    CK(sgn(ax_strncmp(s,t,m))==sgn(strncmp(s,t,m)));
    CK(ax_strchr(s,ch)==strchr(s,ch));
    CK(sgn(ax_memcmp(s,t,m>39?39:m))==sgn(memcmp(s,t,m>39?39:m)));
  }
  /* unsigned compare and edge cases */
  CK(ax_memcmp("\x80","\x7f",1)>0); CK(ax_memcmp("\x00","\xff",1)<0);
  CK(ax_strcmp("\x80","\x7f")>0); CK(ax_strncmp("\x80","\x7f",1)>0);
  CK(ax_strcmp("","")==0); CK(ax_strcmp("a","")>0); CK(ax_strcmp("","a")<0);
  CK(ax_strncmp("abc\0x","abc\0y",5)==0); CK(ax_strncmp("abc","abd",3)<0);
  CK(ax_strnlen("abc",3)==3); CK(ax_strnlen("abc",2)==2); CK(ax_strnlen("abc",99)==3);
  CK(*ax_strchr("abc",0x163)=='c');
  { unsigned char b[4]; ax_memset(b,0x1ff,4); CK(b[0]==0xff&&b[3]==0xff); }
  { char x[4]; CK(ax_memcpy(x,"abc",4)==x); CK(ax_memmove(x,"abc",4)==x); CK(ax_memset(x,0,4)==x);}
  puts(fails?"ref string test: FAIL":"ref string test: PASS"); return fails!=0; }
