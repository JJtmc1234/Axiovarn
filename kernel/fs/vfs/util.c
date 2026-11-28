/* SPDX-License-Identifier: GPL-3.0-only */
#include "vfs_internal.h"
size_t ax_strlen_(const char *s){ size_t n=0; while(s[n]) n++; return n; }
int ax_streq_(const char *a,const char *b){ while(*a && *a==*b){a++;b++;} return *a==*b; }
static char fold_(char c){ return (c>='A'&&c<='Z')?(char)(c+32):c; }
int ax_streq_nocase_(const char *a,const char *b){ while(*a && fold_(*a)==fold_(*b)){a++;b++;} return *a==*b; }
int ax_opt_has_(const char *opts,const char *key){
    size_t n=ax_strlen_(key);
    for(const char *p=opts;p&&*p;){
        size_t i=0; while(p[i] && p[i]!=',') i++;
        if(i==n){ size_t k=0; while(k<n && p[k]==key[k]) k++; if(k==n) return 1; }
        p+=i; if(*p==',') p++;
    }
    return 0;
}
void ax_memcpy_(void *d,const void *s,size_t n){ char *x=d; const char *y=s; while(n--) *x++=*y++; }
int ax_name_ok_(const char *name){
    size_t n;
    if(!name || !*name) return -AX_EINVAL;
    n=ax_strlen_(name);
    if(n>AX_NAME_MAX) return -AX_ENAMETOOLONG;
    for(size_t i=0;i<n;i++) if(name[i]=='/') return -AX_EINVAL;
    return 0;
}
int ax_sb_rdonly_(const ax_super *sb){
    return (sb->flags & AX_SB_RDONLY) || (sb->type->flags & AX_FS_RDONLY);
}
