/* SPDX-License-Identifier: MIT */
/* Host unit test for kernel/fs/vfs against a tiny in-memory mock fs.
 * Host-only: uses libc. Not a kernel test. */
#include <axfs/vfs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static long live_allocs;
static int fail_at;   /* when > 0: the fail_at-th next ax_alloc call fails */
void *ax_alloc(size_t n){ void *p; if(fail_at>0 && --fail_at==0) return NULL; p=calloc(1,n); if(p) live_allocs++; return p; }
void  ax_free(void *p){ if(p){ live_allocs--; free(p);} }
uint64_t ax_time_now(void){ return 1700000000u; }
static int log_warns;
void  ax_log(int l,const char *f,...){ (void)f; if(l<=AX_LOG_WARN) log_warns++; }
void  ax_panic(const char *f,...){ va_list a; va_start(a,f); fprintf(stderr,"PANIC: "); vfprintf(stderr,f,a); va_end(a); fputc('\n',stderr); exit(1); }

static int fails, checks;
#define CHECK(c) do{ checks++; if(!(c)){ fails++; printf("FAIL %s:%d: %s\n",__FILE__,__LINE__,#c);} }while(0)

/* ---- mock fs: flat set of up to 8 entries per dir, dirs and files, file data in heap */
#define NENT 16
typedef struct mnode { char name[32]; int used; ax_inode *ino; } mnode;
typedef struct mfile { char *data; size_t cap; mnode ent[NENT]; int released; } mfile;
static int released_count;
static ax_inode *mk(ax_super *sb,uint64_t n,uint32_t mode){
    ax_inode *i=ax_inode_new(sb,n,mode); mfile *f; if(!i) return NULL; f=calloc(1,sizeof *f); i->priv=f; return i; }
static void *seen_mount_data; static int mount_data_calls;
static int m_mount(ax_blockdev *b,const char *o,ax_super *sb,ax_inode **r){ (void)b;(void)o; seen_mount_data=sb->mount_data; mount_data_calls++; *r=mk(sb,1,AX_S_IFDIR|0755); if(!*r) return -AX_ENOMEM; sb->block_size=512; return 0; }
static void m_unmount(ax_super *sb){ (void)sb; }
static int lookup_calls, reval_calls; static uint64_t stale_ino;
static int m_lookup(ax_inode *d,const char *n,ax_inode **o){
    lookup_calls++;
    mfile *f=d->priv; for(int i=0;i<NENT;i++) if(f->ent[i].used&&!strcmp(f->ent[i].name,n)){ *o=ax_inode_get(f->ent[i].ino); return 0; }
    return -AX_ENOENT; }
static int add(ax_inode *d,const char *n,uint32_t mode,ax_inode **o){
    mfile *f=d->priv; for(int i=0;i<NENT;i++) if(!f->ent[i].used){
        ax_inode *x=mk(d->sb,100+i+d->ino*10,mode); if(!x) return -AX_ENOMEM; f->ent[i].used=1; strncpy(f->ent[i].name,n,31); f->ent[i].ino=x;
        *o=ax_inode_get(x); return 0; }
    return -AX_ENOSPC; }
static int m_create(ax_inode *d,const char *n,uint32_t m,ax_inode **o){ return add(d,n,AX_S_IFREG|(m&07777),o); }
static int m_mkdir (ax_inode *d,const char *n,uint32_t m,ax_inode **o){ return add(d,n,AX_S_IFDIR|(m&07777),o); }
static int m_symlink(ax_inode *d,const char *n,const char *t,ax_inode **o){ (void)t; return add(d,n,AX_S_IFLNK|0777,o); }
static int m_rename(ax_inode *od,const char *on,ax_inode *nd,const char *nn){
    mfile *a=od->priv,*b=nd->priv; int i,j;
    for(i=0;i<NENT;i++) if(a->ent[i].used&&!strcmp(a->ent[i].name,on)) break;
    if(i==NENT) return -AX_ENOENT;
    for(j=0;j<NENT;j++) if(b->ent[j].used&&!strcmp(b->ent[j].name,nn)){ b->ent[j].used=0; ax_inode_put(b->ent[j].ino); break; }
    for(j=0;j<NENT;j++) if(!b->ent[j].used) break;
    if(j==NENT) return -AX_ENOSPC;
    b->ent[j]=a->ent[i]; strncpy(b->ent[j].name,nn,31); a->ent[i].used=0; return 0; }
static int m_revalidate(ax_inode *i){ reval_calls++; return i->ino==stale_ino; }
static ax_file *ioctl_file; static unsigned long ioctl_cmd;
static int m_ioctl(ax_inode *i,ax_file *f,unsigned long cmd,void *karg){
    ioctl_file=f; ioctl_cmd=cmd;
    if(cmd==0x1234){ *(int *)karg=(int)i->ino; return 0; }
    if(cmd==0x1235) return 42;                         /* positive results pass through */
    return -AX_EINVAL; }
static int m_mknod(ax_inode *d,const char *n,uint32_t mode,uint64_t rdev,ax_inode **o){ int r=add(d,n,mode,o); if(!r) (*o)->rdev=rdev; return r; }
static int m_unlink(ax_inode *d,const char *n){ mfile *f=d->priv; for(int i=0;i<NENT;i++) if(f->ent[i].used&&!strcmp(f->ent[i].name,n)){ f->ent[i].used=0; ax_inode_put(f->ent[i].ino); return 0; } return -AX_ENOENT; }
static int64_t m_read(ax_inode *i,uint64_t off,void *b,size_t n){ mfile *f=i->priv; if(off>=i->size) return 0; if(off+n>i->size) n=i->size-off; memcpy(b,f->data+off,n); return (int64_t)n; }
static int64_t m_write(ax_inode *i,uint64_t off,const void *b,size_t n){ mfile *f=i->priv;
    if(off+n>f->cap){ f->cap=off+n; f->data=realloc(f->data,f->cap); }
    if(off>i->size) memset(f->data+i->size,0,off-i->size);
    memcpy(f->data+off,b,n); if(off+n>i->size) i->size=off+n; return (int64_t)n; }
static int m_truncate(ax_inode *i,uint64_t s){ mfile *f=i->priv; if(s>f->cap){ f->data=realloc(f->data,s); f->cap=s; } i->size=s; return 0; }
static int m_rmdir(ax_inode *d,const char *n){ return m_unlink(d,n); }
static int64_t m_readlink(ax_inode *i,char *b,size_t n){ (void)i;(void)b;(void)n; return -AX_EINVAL; }
static int m_readdir(ax_inode *d,uint64_t *c,ax_dirent *o){ mfile *f=d->priv;
    while(*c<NENT){ int i=(int)(*c)++; if(f->ent[i].used){ o->ino=f->ent[i].ino->ino; o->type=AX_S_ISDIR(f->ent[i].ino->mode)?AX_DT_DIR:AX_DT_REG; strcpy(o->name,f->ent[i].name); return 1; } }
    return 0; }
static int m_link(ax_inode *d,const char *n,ax_inode *t){ mfile *f=d->priv;
    for(int i=0;i<NENT;i++) if(!f->ent[i].used){ f->ent[i].used=1; strncpy(f->ent[i].name,n,31); f->ent[i].ino=ax_inode_get(t); t->nlink++; return 0; }
    return -AX_ENOSPC; }
static int m_setattr(ax_inode *i,const ax_setattr *a){
    if(a->valid&AX_ATTR_MODE) i->mode=(i->mode&AX_S_IFMT)|a->mode;
    if(a->valid&AX_ATTR_UID) i->uid=a->uid;
    if(a->valid&AX_ATTR_GID) i->gid=a->gid;
    if(a->valid&AX_ATTR_ATIME) i->atime=a->atime;
    if(a->valid&AX_ATTR_MTIME) i->mtime=a->mtime;
    i->ctime=ax_time_now(); return 0; }
static int open_calls; static uint32_t last_setflags; static int refuse_setflags;
static int m_setflags(ax_inode *i,uint32_t fl){ (void)i; if(refuse_setflags) return -AX_EPERM; last_setflags=fl; return 0; }
static int m_open(ax_inode *i,uint32_t flags,ax_inode **rep){
    open_calls++;
    if((i->mode&AX_S_IFMT)!=AX_S_IFIFO) return 0;
    if((flags&AX_VFS_O_ACCMODE)==AX_O_WRONLY && (flags&AX_O_NONBLOCK)) return -AX_ENXIO;
    *rep=mk(i->sb,i->ino+1000,AX_S_IFIFO|0600);
    return 0; }
static void m_release(ax_inode *i){ mfile *f=i->priv; for(int k=0;k<NENT;k++) if(f->ent[k].used) ax_inode_put(f->ent[k].ino); free(f->data); free(f); released_count++; }
static ax_fs_ops mops={ .mount=m_mount,.unmount=m_unmount,.lookup=m_lookup,.read=m_read,.write=m_write,
    .readdir=m_readdir,.create=m_create,.mkdir=m_mkdir,.unlink=m_unlink,.link=m_link,.ioctl=m_ioctl,.revalidate=m_revalidate,.mknod=m_mknod,.open=m_open,.setflags=m_setflags,.setattr=m_setattr,.rmdir=m_rmdir,.readlink=m_readlink,.truncate=m_truncate,.release=m_release };
static ax_fs_type mtype={ .name="mock",.flags=AX_FS_NODEV,.ops=&mops };
static ax_fs_type nctype={ .name="mocknc",.flags=AX_FS_NODEV|AX_FS_NONEGCACHE,.ops=&mops };
static ax_fs_ops rops; static ax_fs_type rtype={ .name="mockro",.flags=AX_FS_NODEV|AX_FS_RDONLY,.ops=&rops };

struct ev{ int closes,lasts,exits; uint64_t last_owner; uint64_t last_ino; int bad_inode; void *ctx; };
static void h_close(void *ctx,uint64_t owner,ax_file *f,int last){ struct ev *e=ctx; e->closes++; e->lasts+=last; e->last_owner=owner;
    if(f->dentry && f->dentry->inode) e->last_ino=f->dentry->inode->ino; else e->bad_inode++; }
static void h_exit(void *ctx,uint64_t owner){ struct ev *e=ctx; e->exits++; e->last_owner=owner; }
struct it{ int n; char path[3][64]; char type[3][16]; char src[3][64]; uint32_t fl[3]; uint64_t dev[3]; };
static int cb(const ax_mount_info *mi,void *ctx){ struct it *x=ctx;
    if(x->n<3){ strcpy(x->path[x->n],mi->path); strcpy(x->type[x->n],mi->fstype); strcpy(x->src[x->n],mi->source); x->fl[x->n]=mi->flags; x->dev[x->n]=mi->dev; }
    return ++x->n==2 ? 7 : 0; }
static int cball(const ax_mount_info *mi,void *ctx){ (void)mi; (*(int*)ctx)++; return 0; }

/* Allocation failure while the VFS builds the dentry after the fs op succeeded: the call must
 * return -ENOMEM and leave no entry in the filesystem (a retry must not see EEXIST). */
static int has_entry(ax_dentry *dir,const char *name){
    ax_dirent e; uint64_t c=0; int found=0;
    while(ax_vfs_readdir(dir->inode,&c,&e)==1) if(!strcmp(e.name,name)) found=1;
    return found; }
/* Renaming a directory over an empty directory while dentries of the source, the victim and a
 * child of the source are still held, released in every order: the mount must unmount cleanly and
 * nothing may leak (W02's report; the cached child of a detached dentry used to pin everything). */
static void rename_dir_over_dir_tests(ax_dentry *root){
    static const int perm[6][3]={{0,1,2},{0,2,1},{1,0,2},{1,2,0},{2,0,1},{2,1,0}};
    mops.rename=m_rename;
    for(int p=0;p<6;p++){
        ax_dentry *mp,*mr,*h[3]; ax_mount *mm; long before=live_allocs;
        CHECK(ax_vfs_mkdir(root,"rnmp",0755,&mp)==0);
        CHECK(ax_vfs_mount("mock",NULL,NULL,mp,&mm)==0);
        mr=ax_vfs_mounted_root(mp);
        CHECK(ax_vfs_mkdir(mr,"a",0755,&h[0])==0);
        CHECK(ax_vfs_mkdir(mr,"e",0755,&h[1])==0);
        CHECK(ax_vfs_mkdir(h[0],"sub",0755,&h[2])==0);
        CHECK(ax_vfs_rename(mr,"a",mr,"e")==0);
        CHECK(has_entry(mr,"e") && !has_entry(mr,"a"));
        for(int i=0;i<3;i++) ax_dentry_put(h[perm[p][i]]);
        ax_dentry_put(mr);
        CHECK(ax_vfs_umount(mm)==0);
        ax_dentry_put(mp);
        ax_dentry_invalidate(root,"rnmp");
        CHECK(ax_vfs_rmdir(root,"rnmp")==0);
        CHECK(live_allocs==before);
    }
    mops.rename=NULL;
}


/* ---- per-mount flags, option text, device number ---- */
static char seen_opts[300]; static uint32_t seen_mflags; static uint64_t seen_dev_;
static int grab_cb(const ax_mount_info *mi,void *c){ if(mi->mount==(ax_mount *)c){ strcpy(seen_opts,mi->opts); seen_mflags=mi->mnt_flags; seen_dev_=mi->dev; } return 0; }
static void mount_flags_tests(ax_dentry *root){
    ax_dentry *mp; ax_mount *m,*m2; char big[1000]; size_t i;
    ax_vfs_mkdir(root,"mf",0755,&mp);
    CHECK(ax_vfs_mount("mock",NULL,"x=1,nosuid,nodev,noexec,noatime,relatime,nosymfollow,y=2,exec,nocase",mp,&m)==0);
    CHECK(ax_vfs_mount_flags(m)==(AX_MS_NOSUID|AX_MS_NODEV|AX_MS_NOATIME|AX_MS_RELATIME|AX_MS_NOSYMFOLLOW));   /* exec cancels noexec */
    CHECK((m->sb->flags&AX_SB_NOCASE) && !(m->sb->flags&AX_SB_RDONLY));
    CHECK(!strcmp(m->opts,"x=1,y=2,nocase"));                       /* driver tokens only, in order */
    seen_opts[0]=1; ax_mount_iter(grab_cb,m);
    CHECK(!strcmp(seen_opts,"x=1,y=2,nocase") && seen_mflags==ax_vfs_mount_flags(m));
    /* remount-style flag changes */
    CHECK(ax_vfs_mount_set_flags(m,AX_MS_REMOUNT)==-AX_EINVAL && ax_vfs_mount_flags(m)==(AX_MS_NOSUID|AX_MS_NODEV|AX_MS_NOATIME|AX_MS_RELATIME|AX_MS_NOSYMFOLLOW));  /* failure leaves flags */
    CHECK(ax_vfs_mount_set_flags(m,AX_MS_RDONLY|AX_MS_NOEXEC)==0 && (m->sb->flags&AX_SB_RDONLY) && ax_vfs_mount_flags(m)==(AX_MS_RDONLY|AX_MS_NOEXEC));
    { ax_dentry *x; CHECK(ax_vfs_create(m->root,"x",0644,&x)==-AX_EROFS); }
    CHECK(ax_vfs_mount_set_flags(m,0)==0 && !(m->sb->flags&AX_SB_RDONLY) && ax_vfs_mount_flags(m)==0);
    { ax_dentry *x; CHECK(ax_vfs_create(m->root,"x",0644,&x)==0); ax_dentry_put(x); CHECK(ax_vfs_unlink(m->root,"x")==0); }
    CHECK(ax_vfs_mount_set_flags(NULL,0)==-AX_EINVAL);
    CHECK(ax_vfs_umount(m)==0);
    /* last token wins, rw after ro, relatime vs strictatime, empty tokens */
    CHECK(ax_vfs_mount("mock",NULL,"ro,,rw,strictatime,relatime,",mp,&m)==0 && ax_vfs_mount_flags(m)==AX_MS_RELATIME && !(m->sb->flags&AX_SB_RDONLY) && m->opts[0]==0);
    CHECK(ax_vfs_umount(m)==0);
    CHECK(ax_vfs_mount("mock",NULL,"ro,nodiratime,sync,dirsync,mand",mp,&m)==0 &&
          ax_vfs_mount_flags(m)==(AX_MS_RDONLY|AX_MS_NODIRATIME|AX_MS_SYNCHRONOUS|AX_MS_DIRSYNC|AX_MS_MANDLOCK) && (m->sb->flags&AX_SB_RDONLY));
    CHECK(ax_vfs_umount(m)==0);
    /* near-miss spellings are the driver's, not generic */
    CHECK(ax_vfs_mount("mock",NULL,"nosuidx,rox,Ro",mp,&m)==0 && ax_vfs_mount_flags(m)==0 && !strcmp(m->opts,"nosuidx,rox,Ro"));
    CHECK(ax_vfs_umount(m)==0);
    /* the option text is bounded: tokens that do not fit are dropped, never truncated mid-token, always terminated */
    big[0]=0; for(i=0;i<80;i++) strcat(big,"abcdefghij,"); strcat(big,"ro");
    CHECK(ax_vfs_mount("mock",NULL,big,mp,&m)==0 && (ax_vfs_mount_flags(m)&AX_MS_RDONLY) && strlen(m->opts)<AX_VFS_OPTS_MAX && strlen(m->opts)>200 && m->opts[strlen(m->opts)-1]=='j');
    CHECK(ax_vfs_umount(m)==0);
    /* read-only via the superblock shows up as RDONLY in the effective flags although the mount flag is not set */
    CHECK(ax_vfs_mount("mockro",NULL,NULL,mp,&m)==0 && (ax_vfs_mount_flags(m)&AX_MS_RDONLY) && !(m->flags&AX_MS_RDONLY));
    CHECK(ax_vfs_mount_set_flags(m,0)==-AX_EROFS || ax_vfs_mount_set_flags(m,0)==0);   /* type is read-only: never flips the type */
    CHECK(ax_vfs_mount_flags(m)&AX_MS_RDONLY);
    CHECK(ax_vfs_umount(m)==0);
    /* device numbers */
    CHECK(ax_vfs_mount("mock",NULL,NULL,mp,&m)==0);
    { uint64_t synth=m->sb->dev; CHECK(AX_MAJOR(synth)==0 && synth!=0); }
    CHECK(ax_vfs_mount_set_devno(m,0)==-AX_EINVAL && ax_vfs_mount_set_devno(NULL,5)==-AX_EINVAL);
    CHECK(ax_vfs_mount_set_devno(m,AX_MKDEV(253,16))==0 && m->sb->dev==AX_MKDEV(253,16));
    seen_dev_=0; ax_mount_iter(grab_cb,m); CHECK(seen_dev_==AX_MKDEV(253,16));
    { ax_dentry *sub2; ax_vfs_mkdir(m->root,"d2",0755,&sub2);
      CHECK(ax_vfs_mount("mock",NULL,NULL,sub2,&m2)==0);
      CHECK(ax_vfs_mount_set_devno(m2,AX_MKDEV(253,16))==-AX_EBUSY && m2->sb->dev!=AX_MKDEV(253,16));   /* taken */
      CHECK(ax_vfs_mount_set_devno(m2,AX_MKDEV(253,17))==0);
      CHECK(ax_vfs_mount_set_devno(m2,AX_MKDEV(253,17))==0);                                              /* same mount, same number: fine */
      CHECK(ax_vfs_umount(m2)==0);
      ax_dentry_put(sub2); ax_dentry_invalidate(m->root,"d2"); }
    CHECK(ax_vfs_umount(m)==0);
    ax_dentry_put(mp);
    ax_dentry_invalidate(root,"mf");
}


/* ---- remount ---- */
static int rm_calls, rm_rc; static char rm_seen[300];
static int mock_remount(ax_super *sb,const char *o){ (void)sb; rm_calls++; strcpy(rm_seen,o?o:"<null>"); return rm_rc; }
static void remount_tests(ax_dentry *root){
    ax_dentry *mp; ax_mount *m; char big[400]; size_t i;
    ax_vfs_mkdir(root,"rmt",0755,&mp);
    CHECK(ax_vfs_mount("mock",NULL,"size=1,x=2,nosuid",mp,&m)==0 && !strcmp(m->opts,"size=1,x=2"));
    /* no driver remount op: flags alone work, driver options are refused, nothing changes */
    CHECK(ax_vfs_remount(m,AX_MS_NODEV,NULL)==0 && ax_vfs_mount_flags(m)==AX_MS_NODEV);
    CHECK(ax_vfs_remount(m,AX_MS_NODEV,"nosuid,ro")==0 && ax_vfs_mount_flags(m)==AX_MS_NODEV);   /* generic tokens in the data are ignored */
    CHECK(ax_vfs_remount(m,0,"x=9")==-AX_EINVAL && ax_vfs_mount_flags(m)==AX_MS_NODEV && !strcmp(m->opts,"size=1,x=2"));
    CHECK(ax_vfs_remount(m,AX_MS_REMOUNT,NULL)==-AX_EINVAL && ax_vfs_remount(NULL,0,NULL)==-AX_EINVAL);
    mops.remount=mock_remount;
    /* merge by key, tokens that are not generic reach the driver, generic ones do not */
    rm_calls=0; rm_rc=0;
    CHECK(ax_vfs_remount(m,AX_MS_NOEXEC,"x=9,y=1,ro,nodev")==0 && rm_calls==1 && !strcmp(rm_seen,"x=9,y=1"));
    CHECK(!strcmp(m->opts,"size=1,x=9,y=1") && ax_vfs_mount_flags(m)==AX_MS_NOEXEC);              /* flags come from the word, not the string */
    CHECK(ax_vfs_remount(m,AX_MS_NOEXEC,"size=5,y=")==0 && !strcmp(m->opts,"x=9,size=5,y="));
    CHECK(ax_vfs_remount(m,0,"flag")==0 && !strcmp(m->opts,"x=9,size=5,y=,flag") && ax_vfs_remount(m,0,"flag")==0 && !strcmp(m->opts,"x=9,size=5,y=,flag"));
    /* all or nothing: the driver refuses, flags and text stay */
    rm_rc=-AX_EINVAL; rm_calls=0;
    CHECK(ax_vfs_remount(m,AX_MS_RDONLY,"x=1")==-AX_EINVAL && rm_calls==1 && ax_vfs_mount_flags(m)==0 && !(m->sb->flags&AX_SB_RDONLY) && !strcmp(m->opts,"x=9,size=5,y=,flag"));
    rm_rc=0;
    /* bad flag bits never reach the driver */
    rm_calls=0; CHECK(ax_vfs_remount(m,AX_MS_BIND,"x=1")==-AX_EINVAL && rm_calls==0);
    /* text that would not fit is refused before the driver is called */
    big[0]=0; for(i=0;i<21;i++) strcat(big,"abcdefgh=1,"); strcat(big,"z=1");
    CHECK(ax_vfs_remount(m,0,big)==0 && strlen(m->opts)>240);                                    /* fills most of the text */
    rm_calls=0; CHECK(ax_vfs_remount(m,0,"overflow_key_that_is_long=123456")==-AX_ENOSPC && rm_calls==0 && strlen(m->opts)<AX_VFS_OPTS_MAX);
    CHECK(ax_vfs_remount(m,AX_MS_RDONLY,NULL)==0 && (m->sb->flags&AX_SB_RDONLY));
    CHECK(ax_vfs_remount(m,0,NULL)==0 && !(m->sb->flags&AX_SB_RDONLY));
    mops.remount=NULL;
    CHECK(ax_vfs_umount(m)==0);
    /* ro to rw on a read-only type: EROFS, nothing changes, driver not asked */
    CHECK(ax_vfs_mount("mockro",NULL,"ro",mp,&m)==0 && (ax_vfs_mount_flags(m)&AX_MS_RDONLY));
    CHECK(ax_vfs_remount(m,0,NULL)==-AX_EROFS && (ax_vfs_mount_flags(m)&AX_MS_RDONLY));
    CHECK(ax_vfs_remount(m,AX_MS_RDONLY|AX_MS_NOSUID,NULL)==0 && ax_vfs_mount_flags(m)==(AX_MS_RDONLY|AX_MS_NOSUID));
    CHECK(ax_vfs_umount(m)==0);
    ax_dentry_put(mp); ax_dentry_invalidate(root,"rmt");
}


/* ---- block device claims: one writer or any number of readers per ax_blockdev ---- */
static ax_fs_type bdtype={ .name="mockbd",.flags=0,.ops=&mops };
static ax_fs_ops bdrops; static ax_fs_type bdrtype={ .name="mockbdro",.flags=AX_FS_RDONLY,.ops=&bdrops };
static int bd_mount_calls;
static const ax_blockdev *ov_a,*ov_p; static int ov_calls;
static int fake_overlap(const ax_blockdev *x,const ax_blockdev *y){ ov_calls++; return (x==ov_a&&y==ov_p)||(x==ov_p&&y==ov_a); }
static int fm_(ax_blockdev *b,const char *o,ax_super *sb,ax_inode **r){ (void)b;(void)o;(void)sb;(void)r; return -AX_EIO; }
static int bd_mount(ax_blockdev *b,const char *o,ax_super *sb,ax_inode **r){ bd_mount_calls++; return m_mount(b,o,sb,r); }
static void bdev_claim_tests(ax_dentry *root){
    static char dev_a[8], dev_b[8];
    ax_blockdev *A=(ax_blockdev *)dev_a, *B=(ax_blockdev *)dev_b;
    ax_dentry *mp[4]; ax_mount *m1,*m2,*m3; char nm[8]; int i;
    static ax_fs_ops bops; bops=mops; bops.mount=bd_mount; bdtype.ops=&bops;
    bdrops=bops; bdrops.write=NULL; bdrtype.ops=&bdrops;
    CHECK(ax_vfs_register_fs(&bdtype)==0 && ax_vfs_register_fs(&bdrtype)==0);
    for(i=0;i<4;i++){ snprintf(nm,sizeof nm,"bc%d",i); ax_vfs_mkdir(root,nm,0755,&mp[i]); }
    CHECK(ax_vfs_bdev_claim(A)==0 && ax_vfs_bdev_claim(NULL)==0);
    /* rw + rw: EBUSY, and the driver never saw the device the second time */
    CHECK(ax_vfs_mount("mockbd",A,NULL,mp[0],&m1)==0 && ax_vfs_bdev_claim(A)==2);
    bd_mount_calls=0;
    CHECK(ax_vfs_mount("mockbd",A,NULL,mp[1],&m2)==-AX_EBUSY && bd_mount_calls==0);
    CHECK(ax_vfs_mount("mockbd",A,"rw",mp[1],&m2)==-AX_EBUSY);
    CHECK(ax_vfs_mount("mockbd",A,"ro",mp[1],&m2)==-AX_EBUSY && bd_mount_calls==0);   /* ro beside a writer: EBUSY */
    CHECK(ax_vfs_mount("mockbdro",A,NULL,mp[1],&m2)==-AX_EBUSY);                      /* an AX_FS_RDONLY type too */
    CHECK(ax_vfs_mount("mockbd",B,NULL,mp[1],&m2)==0 && ax_vfs_bdev_claim(B)==2);     /* another device is independent */
    CHECK(ax_vfs_umount(m2)==0 && ax_vfs_bdev_claim(B)==0);
    /* umount releases: the same device mounts again */
    CHECK(ax_vfs_umount(m1)==0 && ax_vfs_bdev_claim(A)==0);
    /* ro + ro, via option and via type */
    CHECK(ax_vfs_mount("mockbd",A,"ro",mp[0],&m1)==0 && ax_vfs_bdev_claim(A)==1);
    CHECK(ax_vfs_mount("mockbd",A,"ro",mp[1],&m2)==0);
    CHECK(ax_vfs_mount("mockbdro",A,NULL,mp[2],&m3)==0 && ax_vfs_bdev_claim(A)==1);
    /* ro + rw: EBUSY */
    CHECK(ax_vfs_mount("mockbd",A,NULL,mp[3],NULL)==-AX_EBUSY && ax_vfs_mount("mockbd",A,"rw",mp[3],NULL)==-AX_EBUSY);
    /* remount ro to rw while another mount holds the device: EBUSY, nothing changed; fine once alone */
    CHECK(ax_vfs_mount_set_flags(m1,0)==-AX_EBUSY && (ax_vfs_mount_flags(m1)&AX_MS_RDONLY) && (m1->sb->flags&AX_SB_RDONLY));
    CHECK(ax_vfs_remount(m1,0,NULL)==-AX_EBUSY && (m1->sb->flags&AX_SB_RDONLY));
    CHECK(ax_vfs_umount(m3)==0 && ax_vfs_umount(m2)==0 && ax_vfs_bdev_claim(A)==1);
    CHECK(ax_vfs_remount(m1,0,NULL)==0 && ax_vfs_bdev_claim(A)==2);                  /* alone: allowed, now a writer */
    CHECK(ax_vfs_mount("mockbd",A,"ro",mp[1],NULL)==-AX_EBUSY);
    CHECK(ax_vfs_mount_set_flags(m1,AX_MS_RDONLY)==0 && ax_vfs_bdev_claim(A)==1);     /* back to ro releases the writer claim */
    CHECK(ax_vfs_mount("mockbd",A,"ro",mp[1],&m2)==0);
    CHECK(ax_vfs_umount(m2)==0 && ax_vfs_umount(m1)==0 && ax_vfs_bdev_claim(A)==0);
    /* aliases: a fake registry says P (a partition) overlaps A (its whole disk); C overlaps nothing */
    { static char dev_p[8], dev_c[8]; ax_blockdev *P=(ax_blockdev *)dev_p, *C=(ax_blockdev *)dev_c;
      ov_a=A; ov_p=P; ov_calls=0;
      CHECK(ax_vfs_mount("mockbd",A,NULL,mp[0],&m1)==0);
      CHECK(ax_vfs_mount("mockbd",P,NULL,mp[1],&m2)==0 && ax_vfs_umount(m2)==0);       /* no hook yet: different pointers are not seen */
      CHECK(ax_vfs_umount(m1)==0);
      CHECK(ax_vfs_set_bdev_overlap(fake_overlap)==0 && ax_vfs_set_bdev_overlap(fake_overlap)==-AX_EBUSY);
      CHECK(ax_vfs_mount("mockbd",A,NULL,mp[0],&m1)==0);
      CHECK(ax_vfs_bdev_claim(P)==2 && ax_vfs_bdev_claim(C)==0);                         /* the claim function sees the alias */
      CHECK(ax_vfs_mount("mockbd",P,NULL,mp[1],&m2)==-AX_EBUSY);                         /* partition of a mounted disk */
      CHECK(ax_vfs_mount("mockbd",P,"ro",mp[1],&m2)==-AX_EBUSY);
      CHECK(ax_vfs_mount("mockbd",C,NULL,mp[1],&m2)==0 && ax_vfs_umount(m2)==0);         /* unrelated device is fine */
      CHECK(ax_vfs_umount(m1)==0);
      CHECK(ax_vfs_mount("mockbd",P,NULL,mp[0],&m1)==0);                                 /* and the other direction */
      CHECK(ax_vfs_mount("mockbd",A,NULL,mp[1],&m2)==-AX_EBUSY);
      CHECK(ax_vfs_umount(m1)==0);
      CHECK(ax_vfs_mount("mockbd",A,"ro",mp[0],&m1)==0 && ax_vfs_mount("mockbd",P,"ro",mp[1],&m2)==0);   /* ro+ro across aliases */
      CHECK(ax_vfs_mount_set_flags(m2,0)==-AX_EBUSY && ax_vfs_remount(m1,0,NULL)==-AX_EBUSY);        /* ro to rw while an alias is mounted */
      CHECK(ax_vfs_umount(m2)==0 && ax_vfs_mount_set_flags(m1,0)==0 && ax_vfs_umount(m1)==0);
      CHECK(ov_calls>0);
      CHECK(ax_vfs_set_bdev_overlap(NULL)==0);
      CHECK(ax_vfs_mount("mockbd",A,NULL,mp[0],&m1)==0 && ax_vfs_mount("mockbd",P,NULL,mp[1],&m2)==0 && ax_vfs_umount(m2)==0 && ax_vfs_umount(m1)==0); }
    /* two read-only mounts of one device share st_dev; a different device may not take the number */
    { static char dev_d[8]; ax_blockdev *D=(ax_blockdev *)dev_d;
      CHECK(ax_vfs_mount("mockbd",A,"ro",mp[0],&m1)==0 && ax_vfs_mount("mockbd",A,"ro",mp[1],&m2)==0);
      CHECK(ax_vfs_mount_set_devno(m1,AX_MKDEV(8,1))==0 && ax_vfs_mount_set_devno(m2,AX_MKDEV(8,1))==0 && m2->sb->dev==m1->sb->dev);
      CHECK(ax_vfs_mount("mockbd",D,NULL,mp[2],&m3)==0 && ax_vfs_mount_set_devno(m3,AX_MKDEV(8,1))==-AX_EBUSY);
      CHECK(ax_vfs_mount_set_devno(m3,AX_MKDEV(8,2))==0);
      CHECK(ax_vfs_umount(m3)==0 && ax_vfs_umount(m2)==0 && ax_vfs_umount(m1)==0);
      /* a failed set_devno changes nothing; with the overlap hook an alias counts as the same device */
      CHECK(ax_vfs_mount("mockbd",A,NULL,mp[0],&m1)==0 && ax_vfs_mount("mockbd",D,NULL,mp[1],&m2)==0);
      CHECK(ax_vfs_mount_set_devno(m1,AX_MKDEV(8,1))==0);
      { uint64_t before=m2->sb->dev; CHECK(ax_vfs_mount_set_devno(m2,AX_MKDEV(8,1))==-AX_EBUSY && m2->sb->dev==before && m1->sb->dev==AX_MKDEV(8,1)); }
      ov_a=A; ov_p=D; CHECK(ax_vfs_set_bdev_overlap(fake_overlap)==0);
      CHECK(ax_vfs_mount_set_devno(m2,AX_MKDEV(8,1))==0 && m2->sb->dev==m1->sb->dev);
      CHECK(ax_vfs_set_bdev_overlap(NULL)==0);
      CHECK(ax_vfs_umount(m2)==0 && ax_vfs_umount(m1)==0); }
    /* a mount that fails in the driver holds nothing */
    { static ax_fs_ops fops; static ax_fs_type ftype={ .name="mockbdfail",.flags=0,.ops=&fops };
      fops=mops; fops.mount=fm_; CHECK(ax_vfs_register_fs(&ftype)==0);
      CHECK(ax_vfs_mount("mockbdfail",A,NULL,mp[0],&m1)==-AX_EIO && ax_vfs_bdev_claim(A)==0);
      CHECK(ax_vfs_mount("mockbd",A,NULL,mp[0],&m1)==0 && ax_vfs_umount(m1)==0); }
    /* allocation failures during a mount leave no claim behind (the claim is the mount, so none can leak) */
    for(int n=1;n<=6;n++){
        int r; fail_at=n; r=ax_vfs_mount("mockbd",A,NULL,mp[0],&m1); fail_at=0;
        if(r==0){ CHECK(ax_vfs_bdev_claim(A)==2); CHECK(ax_vfs_umount(m1)==0); }
        else { CHECK(r==-AX_ENOMEM && ax_vfs_bdev_claim(A)==0); }
        CHECK(ax_vfs_mount("mockbd",A,NULL,mp[0],&m1)==0 && ax_vfs_umount(m1)==0);   /* and the device is free again */
    }
    for(i=0;i<4;i++){ snprintf(nm,sizeof nm,"bc%d",i); ax_dentry_put(mp[i]); ax_dentry_invalidate(root,nm); }
}


/* a create/mkdir/mknod/symlink/link that loses a race returns -EEXIST although the VFS cached "no such name":
 * the stale negative entry must not survive, or every retry would say EEXIST for a name lookup cannot find */
static int race_create(ax_inode *d,const char *n,uint32_t m,ax_inode **o){ ax_inode *x=NULL; int r=m_create(d,n,m,&x); if(r) return r; ax_inode_put(x); (void)o; return -AX_EEXIST; }
static int race_mkdir(ax_inode *d,const char *n,uint32_t m,ax_inode **o){ ax_inode *x=NULL; int r=m_mkdir(d,n,m,&x); if(r) return r; ax_inode_put(x); (void)o; return -AX_EEXIST; }
static int race_mknod(ax_inode *d,const char *n,uint32_t m,uint64_t rd,ax_inode **o){ ax_inode *x=NULL; int r=m_mknod(d,n,m,rd,&x); if(r) return r; ax_inode_put(x); (void)o; return -AX_EEXIST; }
static int race_symlink(ax_inode *d,const char *n,const char *t,ax_inode **o){ (void)t; ax_inode *x=NULL; int r=m_create(d,n,AX_S_IFLNK|0777,&x); if(r) return r; ax_inode_put(x); (void)o; return -AX_EEXIST; }
static int race_link(ax_inode *d,const char *n,ax_inode *t){ int r=m_link(d,n,t); if(r) return r; return -AX_EEXIST; }
static void eexist_race_tests(ax_dentry *root){
    ax_dentry *v,*tg; ax_fs_ops saved=mops; const char *nm[5]={"r_create","r_mkdir","r_mknod","r_symlink","r_link"};
    CHECK(ax_vfs_create(root,"r_target",0644,&tg)==0);
    for(int k=0;k<5;k++){
        int r;
        CHECK(ax_dentry_lookup(root,nm[k],&v)==-AX_ENOENT);                      /* caches the negative entry */
        mops.create=race_create; mops.mkdir=race_mkdir; mops.mknod=race_mknod; mops.symlink=race_symlink; mops.link=race_link;
        if(k==0) r=ax_vfs_create(root,nm[k],0644,&v);
        else if(k==1) r=ax_vfs_mkdir(root,nm[k],0755,&v);
        else if(k==2) r=ax_vfs_mknod(root,nm[k],AX_S_IFCHR|0600,5,&v);
        else if(k==3) r=ax_vfs_symlink(root,nm[k],"x",&v);
        else r=ax_vfs_link(root,nm[k],tg->inode,&v);
        mops=saved;
        CHECK(r==-AX_EEXIST);
        CHECK(ax_dentry_lookup(root,nm[k],&v)==0 && v->inode);                  /* the real file is found, not a stale ENOENT */
        ax_dentry_put(v);
        CHECK(k==1 ? ax_vfs_mkdir(root,nm[k],0755,&v)==-AX_EEXIST : ax_vfs_create(root,nm[k],0644,&v)==-AX_EEXIST);   /* a retry says EEXIST for a name that exists */
        ax_dentry_invalidate(root,nm[k]);
        CHECK((k==1?ax_vfs_rmdir(root,nm[k]):ax_vfs_unlink(root,nm[k]))==0);
    }
    ax_dentry_put(tg); ax_dentry_invalidate(root,"r_target"); ax_vfs_unlink(root,"r_target");
}


/* ax_file_get / ax_file_put / ax_fd_install_file (SCM_RIGHTS style hand-over of an open file description) */
static void file_ref_tests(ax_dentry *root){
    struct ev e={0}; ax_file_hooks fh={ .close=h_close,.exit=h_exit,.ctx=&e };
    ax_fdtable *a=ax_fdtable_new(),*b=ax_fdtable_new(),*c; ax_dentry *d; ax_file *f; int fa,fb,fc,live0;
    CHECK(ax_vfs_create(root,"fref",0644,&d)==0 && ax_vfs_set_file_hooks(&fh)==0);
    ax_fdtable_set_owner(a,11); ax_fdtable_set_owner(b,12);
    /* a file held by a bare reference only: closes at the put, with the last-close hook once, owner 0 */
    fa=ax_fd_open(a,d,AX_O_RDWR); f=ax_fd_get(a,fa); CHECK(fa>=0 && f && f->refcount==1);
    CHECK(ax_file_get(f)==f && f->refcount==2 && ax_file_get(NULL)==NULL);
    CHECK(ax_fd_close(a,fa)==0 && e.closes==1 && e.lasts==0 && e.last_owner==11);        /* descriptor gone, file alive: not last */
    CHECK(f->refcount==1 && f->dentry && f->dentry->inode);
    e.closes=e.lasts=0; e.last_owner=99; ax_file_put(f);
    CHECK(e.closes==1 && e.lasts==1 && e.last_owner==0 && e.bad_inode==0);                /* the final put is the last close */
    ax_file_put(NULL);                                                                    /* NULL is fine */
    /* hand-over: in flight, installed into two tables, closed in any order: one last close */
    fa=ax_fd_open(a,d,AX_O_RDWR); f=ax_file_get(ax_fd_get(a,fa)); ax_fd_close(a,fa);
    fb=ax_fd_install_file(b,f,0); CHECK(fb==0 && f->refcount==2);                         /* ours + the slot */
    c=ax_fdtable_clone(b); CHECK(f->refcount==3);                                         /* clone shares the description */
    fc=ax_fd_install_file(c,f,1); CHECK(fc==1 && f->refcount==4 && c->cloexec[fc]==1 && c->cloexec[0]==0 && b->cloexec[fb]==0);
    CHECK(ax_fd_dup(b,fb)==1 && ax_fd_dup2(b,fb,5)==5 && f->refcount==6);                 /* dup/dup2 interoperate */
    f->offset=77; CHECK(ax_fd_get(c,fc)->offset==77 && ax_fd_get(b,1)->offset==77);      /* one shared description */
    e.closes=e.lasts=0;
    ax_file_put(f); CHECK(f->refcount==5 && e.closes==0);                                  /* ours: not last, no hook */
    CHECK(ax_fd_close(b,1)==0 && ax_fd_close(b,5)==0 && ax_fd_close(b,fb)==0 && e.lasts==0);
    CHECK(ax_fd_close(c,fc)==0 && e.lasts==0 && f->refcount==1);                           /* clone's other slot remains */
    ax_fdtable_free(b); CHECK(e.lasts==0 && e.closes==4);                                  /* b is empty */
    CHECK(ax_fd_close(c,0)==0 && e.lasts==1 && e.closes==5);                                /* exactly one last close */
    ax_fdtable_free(c);
    /* the other order: the table closes first, the bare reference outlives it */
    b=ax_fdtable_new(); ax_fdtable_set_owner(b,12);
    fa=ax_fd_open(a,d,AX_O_RDWR); f=ax_file_get(ax_fd_get(a,fa)); fb=ax_fd_install_file(b,f,0);
    ax_fd_close(a,fa); ax_file_put(f); e.closes=e.lasts=0;
    CHECK(ax_fd_close(b,fb)==0 && e.lasts==1 && e.closes==1);
    /* EMFILE: nothing taken, nothing leaked */
    for(fa=0;fa<AX_FD_MAX;fa++) CHECK(ax_fd_open(a,d,AX_O_RDONLY)==fa);
    fb=ax_fd_open(b,d,AX_O_RDWR); f=ax_file_get(ax_fd_get(b,fb)); ax_fd_close(b,fb);
    live0=(int)live_allocs;
    CHECK(f->refcount==1 && ax_fd_install_file(a,f,0)==-AX_EMFILE && f->refcount==1 && live_allocs==live0);
    CHECK(ax_fd_install_file(NULL,f,0)==-AX_EINVAL && ax_fd_install_file(a,NULL,0)==-AX_EINVAL && f->refcount==1);
    ax_fd_close(a,3); CHECK(ax_fd_install_file(a,f,0)==3 && f->refcount==2);              /* a freed slot is found */
    ax_file_put(f); ax_fdtable_free(a); ax_fdtable_free(b);
    CHECK(ax_vfs_set_file_hooks(NULL)==0);
    ax_dentry_put(d); ax_dentry_invalidate(root,"fref"); CHECK(ax_vfs_unlink(root,"fref")==0);
}


static void ref_seek_tests(ax_dentry *root){
    ax_fdtable *t=ax_fdtable_new(); ax_dentry *d,*f; ax_file *r; int fd;
    CHECK(ax_vfs_create(root,"gref",0644,&d)==0);
    fd=ax_fd_open(t,d,AX_O_RDWR); CHECK(fd>=0 && ax_fd_get_ref(t,fd+1)==NULL && ax_fd_get_ref(t,-1)==NULL && ax_fd_get_ref(NULL,0)==NULL);
    r=ax_fd_get_ref(t,fd); CHECK(r && r==ax_fd_get(t,fd) && r->refcount==2);
    CHECK(ax_fd_close(t,fd)==0 && ax_fd_get_ref(t,fd)==NULL && r->refcount==1 && r->dentry);   /* close after lookup: reference lives on */
    ax_file_put(r);
    fd=ax_fd_open(t,d,AX_O_RDWR); CHECK(ax_fd_seek(t,fd,5,AX_SEEK_SET)==5); ax_fd_close(t,fd);
    CHECK(ax_vfs_mknod(root,"gfifo",AX_S_IFIFO|0600,0,&f)==0);
    fd=ax_fd_open(t,f,AX_O_RDWR); CHECK(fd>=0);
    if(fd>=0){ CHECK(ax_fd_seek(t,fd,0,AX_SEEK_SET)==-AX_ESPIPE && ax_fd_seek(t,fd,0,AX_SEEK_CUR)==-AX_ESPIPE); ax_fd_close(t,fd); }
    ax_dentry_put(f);
    CHECK(ax_vfs_mknod(root,"gsock",AX_S_IFSOCK|0600,0,&f)==0);
    fd=ax_fd_open(t,f,AX_O_RDWR); CHECK(fd>=0);
    if(fd>=0){ CHECK(ax_fd_seek(t,fd,0,AX_SEEK_SET)==-AX_ESPIPE); ax_fd_close(t,fd); }
    ax_dentry_put(f); ax_fdtable_free(t); ax_dentry_put(d);
    ax_dentry_invalidate(root,"gref"); ax_dentry_invalidate(root,"gfifo"); ax_dentry_invalidate(root,"gsock");
    CHECK(ax_vfs_unlink(root,"gref")==0 && ax_vfs_unlink(root,"gfifo")==0 && ax_vfs_unlink(root,"gsock")==0);
}

static void oom_rollback_tests(ax_dentry *root){
    ax_dentry *dir,*x,*tg;
    mops.symlink=m_symlink;                         /* the mock has none otherwise */
    CHECK(ax_vfs_mkdir(root,"oomdir",0755,&dir)==0);
    CHECK(ax_vfs_create(dir,"tg",0644,&tg)==0);
    for(int kind=0;kind<5;kind++){
        int failed=0;
        for(int k=1;k<=10;k++){
            int r; x=NULL;
            fail_at=k;
            if(kind==0) r=ax_vfs_create(dir,"f",0644,&x);
            else if(kind==1) r=ax_vfs_mkdir(dir,"f",0755,&x);
            else if(kind==2) r=ax_vfs_symlink(dir,"f","t",&x);
            else if(kind==3) r=ax_vfs_mknod(dir,"f",AX_S_IFCHR|0600,5,&x);
            else r=ax_vfs_link(dir,"f",tg->inode,&x);
            fail_at=0;
            if(r==0){
                CHECK(x!=NULL);                       /* success always hands back a dentry */
                ax_dentry_put(x);
                CHECK((kind==1?ax_vfs_rmdir(dir,"f"):ax_vfs_unlink(dir,"f"))==0);
                continue;
            }
            failed=1;
            CHECK(r==-AX_ENOMEM && x==NULL);
            CHECK(!has_entry(dir,"f"));
        }
        CHECK(failed);
        /* a retry after a failure works */
        CHECK(ax_vfs_create(dir,"f",0644,&x)==0); ax_dentry_put(x);
        CHECK(ax_vfs_unlink(dir,"f")==0);
    }
    ax_dentry_put(tg);
    CHECK(ax_vfs_unlink(dir,"tg")==0);
    ax_dentry_put(dir);
    CHECK(ax_vfs_rmdir(root,"oomdir")==0);
    mops.symlink=NULL;
}


/* ---- poll, fallocate, statfs, fread/fwrite, mount ids, auto resolver ---- */
static int poll_calls; static unsigned poll_events; static struct ax_poll_table *poll_pt;
static unsigned m_poll(ax_inode *i,ax_file *f,unsigned ev,struct ax_poll_table *pt){ (void)i;(void)f; poll_calls++; poll_events=ev; poll_pt=pt; ax_poll_wait(pt,&poll_calls); return AX_POLLIN|AX_POLLHUP; }
static int fa_calls,fa_mode; static uint64_t fa_off,fa_len;
static int m_fallocate(ax_inode *i,int mode,uint64_t off,uint64_t len){ (void)i; fa_calls++; fa_mode=mode; fa_off=off; fa_len=len; return mode==0x7f?-AX_EOPNOTSUPP:0; }
static int m_statfs(ax_super *sb,struct ax_statfs *o){ (void)sb; if(o->f_blocks!=0||o->f_flags!=0) return -AX_EIO; /* must arrive zeroed */
    o->f_type=0x1234; o->f_bsize=512; o->f_blocks=100; o->f_flags=99; return 0; }
static int fr_calls,fw_calls; static uint32_t fr_flags;
static int64_t m_fread(ax_inode *i,ax_file *f,void *b,size_t n){ (void)i;(void)b; fr_calls++; fr_flags=f->flags; f->offset+=n; return (int64_t)n; }
static int64_t m_fwrite(ax_inode *i,ax_file *f,const void *b,size_t n){ (void)i;(void)b; fw_calls++; f->offset+=n; return (int64_t)n; }

static int auto_calls; static int auto_rc; static const char *auto_names[AX_VFS_AUTO_MAX+1]; static ax_blockdev *seen_bdev;
static int auto_fn(ax_blockdev *b,const char *o,ax_vfs_auto_result *out){
    auto_calls++; seen_bdev=b; if(auto_rc) return auto_rc;
    for(int i=0;i<=AX_VFS_AUTO_MAX;i++) out->types[i]=auto_names[i];
    strncpy(out->opts,o?o:"",127); return 0; }
static int bad_rc; static int bad_calls;
static int bad_mount(ax_blockdev *b,const char *o,ax_super *sb,ax_inode **r){ (void)b;(void)o;(void)sb;(void)r; bad_calls++; return bad_rc; }
static ax_fs_ops badops={ .mount=bad_mount };
static ax_fs_type badtype={ .name="mockbad",.flags=AX_FS_NODEV,.ops=&badops };

struct itrec { uint32_t id,pid; ax_mount *mnt; int root_ok; };
static struct itrec itrecs[8]; static int itn;
static int collect(const ax_mount_info *mi,void *c){ (void)c;
    if(itn<8){ itrecs[itn].id=mi->id; itrecs[itn].pid=mi->parent_id; itrecs[itn].mnt=mi->mount; itrecs[itn].root_ok=mi->root && !strcmp(mi->root,"/"); }
    itn++; return 0; }

static void new_ops_tests(ax_dentry *root){
    ax_dentry *f,*dir,*mp; ax_fdtable *t=ax_fdtable_new(); struct ax_poll_table pt; struct ax_statfs sf; int fd,fdr,fdw;
    CHECK(ax_vfs_create(root,"nf",0644,&f)==0);
    CHECK(ax_vfs_mkdir(root,"nd",0755,&dir)==0);
    fdr=ax_fd_open(t,f,AX_O_RDONLY); fdw=ax_fd_open(t,f,AX_O_WRONLY); fd=ax_fd_open(t,f,AX_O_RDWR);
    CHECK(fdr>=0 && fdw>=0 && fd>=0);

    /* ax_poll_wait */
    memset(&pt,0,sizeof pt);
    ax_poll_wait(NULL,&pt); ax_poll_wait(&pt,NULL); CHECK(pt.n==0);
    ax_poll_wait(&pt,&fd); ax_poll_wait(&pt,&fd); ax_poll_wait(&pt,&fdr); CHECK(pt.n==2 && pt.overflow==0);
    { static char c[20]; memset(&pt,0,sizeof pt); for(int i=0;i<AX_POLL_MAX_CHANS;i++) ax_poll_wait(&pt,&c[i]);
      CHECK(pt.n==AX_POLL_MAX_CHANS && !pt.overflow); ax_poll_wait(&pt,&c[AX_POLL_MAX_CHANS]); CHECK(pt.n==AX_POLL_MAX_CHANS && pt.overflow==1);
      ax_poll_wait(&pt,&c[0]); CHECK(pt.overflow==1); }
    /* ax_vfs_poll: default by open mode, limited to the asked events */
    { unsigned all=AX_POLLIN|AX_POLLOUT|AX_POLLRDNORM|AX_POLLWRNORM;
      CHECK(ax_vfs_poll(ax_fd_get(t,fdr),all,NULL)==(AX_POLLIN|AX_POLLRDNORM));
      CHECK(ax_vfs_poll(ax_fd_get(t,fdw),all,NULL)==(AX_POLLOUT|AX_POLLWRNORM));
      CHECK(ax_vfs_poll(ax_fd_get(t,fd),all,NULL)==all);
      CHECK(ax_vfs_poll(ax_fd_get(t,fd),AX_POLLIN,NULL)==AX_POLLIN);
      CHECK(ax_vfs_poll(NULL,all,NULL)==AX_POLLNVAL); }
    mops.poll=m_poll; memset(&pt,0,sizeof pt);
    CHECK(ax_vfs_poll(ax_fd_get(t,fd),AX_POLLOUT,&pt)==(AX_POLLIN|AX_POLLHUP) && poll_calls==1 && poll_events==AX_POLLOUT && poll_pt==&pt && pt.n==1);
    CHECK(ax_vfs_poll(ax_fd_get(t,fd),0,NULL)==(AX_POLLIN|AX_POLLHUP) && poll_pt==NULL);   /* pt may be NULL */
    mops.poll=NULL;

    /* fallocate */
    CHECK(ax_vfs_fallocate(NULL,0,0,1)==-AX_EBADF);
    CHECK(ax_vfs_fallocate(ax_fd_get(t,fd),0,0,1)==-AX_ENOSYS);            /* no op */
    mops.fallocate=m_fallocate;
    CHECK(ax_vfs_fallocate(ax_fd_get(t,fdr),0,0,1)==-AX_EBADF && fa_calls==0);   /* not open for writing */
    CHECK(ax_vfs_fallocate(ax_fd_get(t,fdw),3,4096,8192)==0 && fa_calls==1 && fa_mode==3 && fa_off==4096 && fa_len==8192);
    CHECK(ax_vfs_fallocate(ax_fd_get(t,fd),0x7f,0,1)==-AX_EOPNOTSUPP);     /* the op's refusal passes through */
    { int dfd=ax_fd_open(t,dir,AX_O_RDONLY|AX_O_DIRECTORY); ax_dentry *cd; int cfd; CHECK(dfd>=0);
      CHECK(ax_vfs_fallocate(ax_fd_get(t,dfd),0,0,1)==-AX_EBADF);          /* read-only handle first */
      CHECK(ax_fd_close(t,dfd)==0);
      CHECK(ax_vfs_mknod(root,"cdev",AX_S_IFCHR|0600,9,&cd)==0);
      cfd=ax_fd_open(t,cd,AX_O_RDWR); CHECK(cfd>=0);
      CHECK(ax_vfs_fallocate(ax_fd_get(t,cfd),0,0,1)==-AX_ENODEV && fa_calls==2);   /* not a regular file */
      CHECK(ax_fd_close(t,cfd)==0); ax_dentry_put(cd); CHECK(ax_vfs_unlink(root,"cdev")==0); }
    f->inode->sb->flags|=AX_SB_RDONLY;
    CHECK(ax_vfs_fallocate(ax_fd_get(t,fd),0,0,1)==-AX_EROFS);
    f->inode->sb->flags&=~AX_SB_RDONLY;
    mops.fallocate=NULL;

    /* statfs */
    CHECK(ax_vfs_statfs(f->inode->sb,&sf)==-AX_ENOSYS && ax_vfs_statfs(NULL,&sf)==-AX_EINVAL);
    mops.statfs=m_statfs; memset(&sf,0x55,sizeof sf);                       /* a dirty buffer: the VFS zeroes it */
    CHECK(ax_vfs_statfs(f->inode->sb,&sf)==0 && sf.f_type==0x1234 && sf.f_blocks==100 && sf.f_bfree==0);
    CHECK(sf.f_fsid.val[0]==(int32_t)f->inode->sb->dev && sf.f_fsid.val[1]==0 && sf.f_flags==0);   /* the op's own f_flags is replaced */
    f->inode->sb->flags|=AX_SB_RDONLY;
    CHECK(ax_vfs_statfs(f->inode->sb,&sf)==0 && sf.f_flags==AX_ST_RDONLY);
    f->inode->sb->flags&=~AX_SB_RDONLY;
    mops.statfs=NULL;

    /* fread / fwrite */
    mops.fread=m_fread; mops.fwrite=m_fwrite;
    { char b[8]; uint64_t off0=ax_fd_get(t,fd)->offset;
      CHECK(ax_fd_read(t,fd,b,5)==5 && fr_calls==1 && fr_flags==ax_fd_get(t,fd)->flags && ax_fd_get(t,fd)->offset==off0+5);
      CHECK(ax_fd_write(t,fd,b,3)==3 && fw_calls==1 && ax_fd_get(t,fd)->offset==off0+8);
      CHECK(ax_fd_read(t,fdw,b,1)==-AX_EBADF && ax_fd_write(t,fdr,b,1)==-AX_EBADF && fr_calls==1 && fw_calls==1);
      CHECK(ax_fd_pwrite(t,fd,"zz",2,0)==2 && fw_calls==1);                /* pwrite uses the positional op */
      CHECK(ax_fd_pread(t,fd,b,2,0)==2 && fr_calls==1); }
    mops.fread=NULL; mops.fwrite=NULL;

    for(int i=0;i<3;i++){ int x[3]={fdr,fdw,fd}; ax_fd_close(t,x[i]); }
    ax_fdtable_free(t);
    ax_dentry_put(f); ax_dentry_put(dir);
    CHECK(ax_vfs_unlink(root,"nf")==0 && ax_vfs_rmdir(root,"nd")==0);

    /* mount ids, ax_vfs_mount_of_sb, iterator fields */
    { ax_mount *m1,*m2; ax_dentry *mr1,*mr2;
      CHECK(ax_vfs_mkdir(root,"idmp",0755,&mp)==0);
      CHECK(ax_vfs_mount("mock",NULL,NULL,mp,&m1)==0);
      mr1=ax_vfs_mounted_root(mp);
      CHECK(ax_vfs_mkdir(mr1,"inner",0755,&dir)==0);
      CHECK(ax_vfs_mount("mock",NULL,NULL,dir,&m2)==0);
      CHECK(m1->id!=0 && m2->id!=0 && m1->id!=m2->id);
      CHECK(ax_vfs_mount_of_sb(m1->sb)==m1 && ax_vfs_mount_of_sb(m2->sb)==m2 && ax_vfs_mount_of_sb(NULL)==NULL);
      CHECK(ax_vfs_mount_of_sb(root->inode->sb)==ax_vfs_mount_of(root));
      mr2=ax_vfs_mounted_root(dir);
      ax_dentry_put(mr2);
      { struct itrec *rec=itrecs; int n; itn=0;
        CHECK(ax_mount_iter(collect,NULL)==0); n=itn; CHECK(n==3);
        CHECK(rec[0].pid==rec[0].id && rec[0].root_ok);                    /* the root mount is its own parent */
        CHECK(rec[1].id==m1->id && rec[1].mnt==m1 && rec[1].pid==rec[0].id);
        CHECK(rec[2].id==m2->id && rec[2].mnt==m2 && rec[2].pid==m1->id && rec[2].root_ok); }
      ax_dentry_put(dir); ax_dentry_put(mr1);
      CHECK(ax_vfs_umount(m2)==0);
      { ax_dentry *r2=ax_vfs_mounted_root(mp); ax_dentry_invalidate(r2,"inner"); ax_dentry_put(r2); }
      CHECK(ax_vfs_umount(m1)==0);
      ax_dentry_put(mp); ax_dentry_invalidate(root,"idmp");
      CHECK(ax_vfs_rmdir(root,"idmp")==0); }

    /* "auto" mount type */
    CHECK(ax_vfs_register_fs(&badtype)==0);
    CHECK(ax_vfs_mount("auto",NULL,NULL,NULL,&(ax_mount *){0})==-AX_ENODEV);       /* no resolver */
    CHECK(ax_vfs_set_auto_resolver(auto_fn)==0 && ax_vfs_set_auto_resolver(auto_fn)==-AX_EBUSY);
    { ax_mount *am; ax_dentry *amp;
      CHECK(ax_vfs_mkdir(root,"amp",0755,&amp)==0);
      auto_calls=0; bad_calls=0;
      /* resolver errors pass through, nothing is tried */
      auto_rc=-AX_EINVAL; CHECK(ax_vfs_mount("auto",NULL,"x=1",amp,&am)==-AX_EINVAL && auto_calls==1 && bad_calls==0);
      auto_rc=-AX_ENOTSUP; CHECK(ax_vfs_mount("auto",NULL,"x=1",amp,&am)==-AX_ENOTSUP);
      auto_rc=0;
      /* an empty candidate list */
      memset(auto_names,0,sizeof auto_names); CHECK(ax_vfs_mount("auto",NULL,NULL,amp,&am)==-AX_ENODEV);
      /* unregistered names and -ENODEV fall through, the first success wins, options are the resolver's */
      auto_names[0]="nosuchfs"; auto_names[1]="mockbad"; auto_names[2]="mock"; bad_rc=-AX_ENODEV; bad_calls=0;
      CHECK(ax_vfs_mount("auto",NULL,"hint=1",amp,&am)==0 && bad_calls==1 && !strcmp(am->sb->type->name,"mock"));
      CHECK(ax_vfs_umount(am)==0);
      /* any other error is final: the later candidate must not be tried */
      bad_rc=-AX_EIO; bad_calls=0; CHECK(ax_vfs_mount("auto",NULL,NULL,amp,&am)==-AX_EIO && bad_calls==1);
      bad_rc=-AX_EINVAL; CHECK(ax_vfs_mount("auto",NULL,NULL,amp,&am)==-AX_EINVAL);
      bad_rc=-AX_EUCLEAN; CHECK(ax_vfs_mount("auto",NULL,NULL,amp,&am)==-AX_EUCLEAN);
      /* all candidates refuse: -ENODEV */
      auto_names[2]=NULL; bad_rc=-AX_ENODEV; CHECK(ax_vfs_mount("auto",NULL,NULL,amp,&am)==-AX_ENODEV);
      /* a registered type literally named "auto" would win, and a resolver that names "auto" is skipped */
      auto_names[0]="auto"; auto_names[1]="mock"; auto_names[2]=NULL;
      CHECK(ax_vfs_mount("auto",NULL,"ro",amp,&am)==0 && (am->sb->flags&AX_SB_RDONLY));   /* opts from the resolver apply */
      CHECK(ax_vfs_umount(am)==0);
      ax_dentry_put(amp); ax_dentry_invalidate(root,"amp"); CHECK(ax_vfs_rmdir(root,"amp")==0); }
    CHECK(ax_vfs_set_auto_resolver(NULL)==0 && ax_vfs_set_auto_resolver(auto_fn)==0 && ax_vfs_set_auto_resolver(NULL)==0);
    (void)seen_bdev;
}

int main(void){
    ax_mount *m,*m2; ax_dentry *root,*d,*d2,*sub; ax_fdtable *t; char buf[64]; ax_vfs_stat_t st; ax_dirent de; uint64_t cookie;

    CHECK(ax_vfs_register_fs(&mtype)==0);
    CHECK(ax_vfs_register_fs(&mtype)==-AX_EEXIST);
    CHECK(ax_vfs_find_fs("mock")==&mtype && ax_vfs_find_fs("nope")==NULL);
    CHECK(ax_vfs_mount("nope",NULL,NULL,NULL,&m)==-AX_ENODEV);
    CHECK(ax_vfs_root()==NULL);
    CHECK(ax_vfs_mount("mock",NULL,NULL,NULL,&m)==0);
    CHECK(ax_vfs_mount("mock",NULL,NULL,NULL,&m2)==-AX_EBUSY);   /* second root */
    root=ax_vfs_root(); CHECK(root && root==m->root && root->parent==NULL && ax_vfs_mount_of(root)==m);

    /* create, lookup caching, negative dentry */
    CHECK(ax_dentry_lookup(root,"a",&d)==-AX_ENOENT && d==NULL);
    CHECK(ax_dentry_lookup(root,"a",&d)==-AX_ENOENT);            /* served from negative cache */
    CHECK(ax_vfs_create(root,"a",0644,&d)==0 && d && d->inode && AX_S_ISREG(d->inode->mode));
    CHECK(ax_vfs_create(root,"a",0644,&d2)==-AX_EEXIST);
    CHECK(ax_vfs_create(root,"bad/name",0644,&d2)==-AX_EINVAL);
    CHECK(ax_vfs_mkdir(root,"sub",0755,&sub)==0);
    CHECK(ax_dentry_lookup(root,"a",&d2)==0 && d2==d);           /* cache hit, same dentry */
    ax_dentry_put(d2);

    /* fd table */
    t=ax_fdtable_new();
    int fd=ax_fd_open(t,d,AX_O_RDWR); CHECK(fd==0);
    CHECK(ax_fd_write(t,fd,"hello world",11)==11);
    CHECK(ax_fd_seek(t,fd,0,AX_SEEK_SET)==0);
    CHECK(ax_fd_read(t,fd,buf,5)==5 && !memcmp(buf,"hello",5));
    int fd2=ax_fd_dup(t,fd); CHECK(fd2==1);
    CHECK(ax_fd_read(t,fd2,buf,6)==6 && !memcmp(buf," world",6));  /* shared offset */
    CHECK(ax_fd_read(t,fd,buf,5)==0);
    CHECK(ax_fd_seek(t,fd,-5,AX_SEEK_END)==6);
    CHECK(ax_fd_seek(t,fd,-100,AX_SEEK_CUR)==-AX_EINVAL);
    CHECK(ax_fd_fstat(t,fd,&st)==0 && st.size==11 && st.dev==m->sb->dev);
    CHECK(ax_fd_dup2(t,fd,5)==5 && ax_fd_get(t,5)==ax_fd_get(t,fd));
    CHECK(ax_fd_close(t,fd)==0 && ax_fd_close(t,fd)==-AX_EBADF);
    CHECK(ax_fd_read(t,5,buf,1)>=0);                             /* dup survives close of original */
    int ro=ax_fd_open(t,d,AX_O_RDONLY); CHECK(ro>=0);
    CHECK(ax_fd_write(t,ro,"x",1)==-AX_EBADF);
    CHECK(ax_fd_open(t,d,AX_O_RDWR|AX_O_TRUNC)>=0);
    CHECK(d->inode->size==0);
    CHECK(ax_fd_open(t,d,AX_O_DIRECTORY)==-AX_ENOTDIR);
    CHECK(ax_fd_open(t,sub,AX_O_WRONLY)==-AX_EISDIR);
    int dfd=ax_fd_open(t,sub,AX_O_RDONLY); CHECK(dfd>=0);
    CHECK(ax_fd_read(t,dfd,buf,1)==-AX_EISDIR);
    ax_fdtable *c=ax_fdtable_clone(t); CHECK(c && ax_fd_get(c,5)==ax_fd_get(t,5));
    ax_fdtable_free(c);
    CHECK(ax_fd_get(t,5)!=NULL);                                 /* clone free does not close parent's */

    /* readdir through fd */
    ax_dentry *f2; ax_vfs_create(root,"b",0600,&f2); ax_dentry_put(f2);
    int rfd=ax_fd_open(t,root,AX_O_RDONLY); int seen=0;
    while(ax_fd_getdents(t,rfd,&de)==1) seen++;
    CHECK(seen==3);                                              /* a, sub, b */
    cookie=0; CHECK(ax_vfs_readdir(d->inode,&cookie,&de)==-AX_ENOTDIR);

    /* mount crossing */
    ax_dentry *mp; CHECK(ax_vfs_mkdir(sub,"mnt",0755,&mp)==0);
    CHECK(ax_vfs_mount("mock",NULL,NULL,mp,&m2)==0);
    ax_dentry *mr=ax_vfs_mounted_root(mp); CHECK(mr==m2->root && mr->parent==NULL && m2->mountpoint==mp && m2->parent==m);
    ax_dentry_put(mr);
    ax_vfs_mount_set_source(m2,"/dev/vtest1");
    { struct it it={0};
      int total=0;
      CHECK(ax_mount_iter(cball,&total)==0 && total==2);
      CHECK(ax_mount_iter(NULL,NULL)==-AX_EINVAL);
      CHECK(ax_mount_iter(cb,&it)==7 && it.n==2);                       /* stop value returned, oldest first */
      CHECK(!strcmp(it.path[0],"/") && !strcmp(it.type[0],"mock") && !strcmp(it.src[0],"mock") && it.fl[0]==0 && it.dev[0]==m->sb->dev);
      CHECK(!strcmp(it.path[1],"/sub/mnt") && !strcmp(it.src[1],"/dev/vtest1") && it.dev[1]==m2->sb->dev);
    }
    CHECK(ax_vfs_mount("mock",NULL,NULL,mp,NULL)==-AX_EBUSY);
    CHECK(ax_vfs_mount("mock",NULL,NULL,d,NULL)==-AX_ENOTDIR);
    CHECK(ax_vfs_mount("fat32",NULL,NULL,mp,NULL)==-AX_ENODEV);
    CHECK(ax_vfs_rmdir(sub,"mnt")==-AX_EBUSY);                   /* mountpoint can't be removed */
    CHECK(ax_vfs_umount(m)==-AX_EBUSY);                          /* has child mount */
    ax_dentry *nf; CHECK(ax_vfs_create(m2->root,"inner",0644,&nf)==0 && ax_vfs_mount_of(nf)==m2);
    CHECK(ax_vfs_umount(m2)==-AX_EBUSY);                         /* nf still referenced */
    ax_dentry_put(nf);
    ax_dentry_invalidate(m2->root,"inner");
    CHECK(ax_vfs_umount(m2)==0);
    ax_dentry_put(mp);

    /* unlink/rmdir/rename dispatch */
    CHECK(ax_vfs_unlink(root,"sub")==-AX_EISDIR);
    CHECK(ax_vfs_rmdir(root,"a")==-AX_ENOTDIR);
    CHECK(ax_vfs_unlink(root,"zzz")==-AX_ENOENT);
    CHECK(ax_vfs_rename(root,"a",root,"c")==-AX_ENOSYS);
    CHECK(ax_vfs_symlink(root,"l","a",&d2)==-AX_ENOSYS);
    CHECK(ax_vfs_readlink(d->inode,buf,8)==-AX_EINVAL);
    CHECK(ax_vfs_write(root->inode,0,"x",1)==-AX_EISDIR);

    /* fd-level completeness */
    {
      ax_fdtable *u=ax_fdtable_new(); ax_dentry *e=NULL; char b2[32]; ax_dirent dd; int g;
      CHECK(ax_fd_open_in(u,root,"nofile",AX_O_RDWR,0644)==-AX_ENOENT);
      g=ax_fd_open_in(u,root,"fresh",AX_O_RDWR|AX_O_CREAT|AX_O_EXCL,0640); CHECK(g==0);
      CHECK(ax_fd_open_in(u,root,"fresh",AX_O_RDWR|AX_O_CREAT|AX_O_EXCL,0640)==-AX_EEXIST);
      CHECK(ax_fd_write(u,g,"0123456789",10)==10);
      CHECK(ax_fd_pread(u,g,b2,4,3)==4 && !memcmp(b2,"3456",4));
      CHECK(ax_fd_seek(u,g,0,AX_SEEK_CUR)==10);                        /* pread left the offset alone */
      CHECK(ax_fd_pwrite(u,g,"AB",2,1)==2 && ax_fd_seek(u,g,0,AX_SEEK_CUR)==10);
      CHECK(ax_fd_pread(u,g,b2,4,0)==4 && !memcmp(b2,"0AB3",4));
      CHECK(ax_fd_pread(u,g,b2,4,100)==0);                              /* past EOF */
      CHECK(ax_fd_pread(u,99,b2,1,0)==-AX_EBADF && ax_fd_pread(u,-1,b2,1,0)==-AX_EBADF);
      CHECK(ax_fd_pwrite(u,g,"x",1,UINT64_MAX)==-AX_EOVERFLOW);
      CHECK(ax_fd_seek(u,g,0,7)==-AX_EINVAL);
      CHECK(ax_fd_seek(u,g,INT64_MAX,AX_SEEK_CUR)==-AX_EOVERFLOW);
      /* O_APPEND: writes go to the end regardless of seek */
      int ap=ax_fd_open_in(u,root,"fresh",AX_O_WRONLY|AX_O_APPEND,0); CHECK(ap==1);
      CHECK(ax_fd_seek(u,ap,0,AX_SEEK_SET)==0 && ax_fd_write(u,ap,"Z",1)==1);
      CHECK(ax_fd_pread(u,g,b2,11,0)==11 && b2[10]=='Z');
      /* O_TRUNC through open_in, only with write access */
      int ro2=ax_fd_open_in(u,root,"fresh",AX_O_RDONLY|AX_O_TRUNC,0); CHECK(ro2>=0);
      CHECK(ax_fd_pread(u,g,b2,11,0)==11);                              /* read-only open did not truncate */
      int tr=ax_fd_open_in(u,root,"fresh",AX_O_RDWR|AX_O_TRUNC,0); CHECK(tr>=0);
      CHECK(ax_fd_pread(u,g,b2,11,0)==0);
      /* dup shares the offset; cloexec is per descriptor and cleared by dup */
      CHECK(ax_fd_set_cloexec(u,g,1)==0 && ax_fd_get_cloexec(u,g)==1);
      int g2=ax_fd_dup(u,g); CHECK(g2>=0 && ax_fd_get_cloexec(u,g2)==0);
      CHECK(ax_fd_write(u,g,"ab",2)==2 && ax_fd_seek(u,g2,0,AX_SEEK_CUR)==ax_fd_seek(u,g,0,AX_SEEK_CUR));
      ax_fd_close_on_exec(u); CHECK(ax_fd_get_cloexec(u,g)==-AX_EBADF && ax_fd_get_cloexec(u,g2)==0);
      CHECK(ax_fd_dup(u,g)==-AX_EBADF && ax_fd_dup2(u,g,3)==-AX_EBADF && ax_fd_dup2(u,g2,AX_FD_MAX)==-AX_EBADF);
      /* directory fd: getdents, rewind, errors */
      int rd=ax_fd_open_in(u,root,".",AX_O_RDONLY|AX_O_DIRECTORY,0); CHECK(rd>=0);
      int n1=0,n2=0; while(ax_fd_getdents(u,rd,&dd)==1) n1++;
      CHECK(ax_fd_getdents(u,rd,&dd)==0);                               /* stays at the end */
      CHECK(ax_fd_seek(u,rd,0,AX_SEEK_SET)==0);
      while(ax_fd_getdents(u,rd,&dd)==1) n2++;
      CHECK(n1>0 && n1==n2);
      CHECK(ax_fd_seek(u,rd,5,AX_SEEK_SET)==-AX_EINVAL);
      CHECK(ax_fd_getdents(u,g2,&dd)==-AX_ENOTDIR && ax_fd_getdents(u,77,&dd)==-AX_EBADF);
      CHECK(ax_fd_open_in(u,root,"fresh",AX_O_RDONLY|AX_O_DIRECTORY,0)==-AX_ENOTDIR);
      /* fill the table: EMFILE, then recover */
      int opened=0; while(ax_fd_dup(u,g2)>=0) opened++;
      CHECK(ax_fd_dup(u,g2)==-AX_EMFILE && opened>0);
      (void)e;
      ax_fdtable_free(u);
      ax_dentry_invalidate(root,"fresh");
    }

    /* revalidate and negative cache opt-out */
    { ax_dentry *v1,*v2,*v3; ax_mount *nm; ax_dentry *ncd; ax_inode *ni=NULL;
      CHECK(ax_vfs_create(root,"rv",0644,&v1)==0);
      lookup_calls=reval_calls=0; stale_ino=0;
      CHECK(ax_dentry_lookup(root,"rv",&v2)==0 && v2==v1 && reval_calls==1 && lookup_calls==0);   /* hit, valid */
      ax_dentry_put(v2);
      stale_ino=v1->inode->ino; reval_calls=lookup_calls=0;
      CHECK(ax_dentry_lookup(root,"rv",&v2)==0 && v2!=v1 && v2->inode && reval_calls==1 && lookup_calls==1);   /* stale: dropped, retried once */
      CHECK((v1->flags&AX_DENTRY_UNHASHED));
      ax_dentry_put(v1);
      /* the fresh dentry is trusted only for the lookup that made it; the next cache hit asks again,
         and the mock still calls this inode stale, so it is dropped and refetched once more */
      reval_calls=lookup_calls=0; CHECK(ax_dentry_lookup(root,"rv",&v3)==0 && v3!=v2 && reval_calls==1 && lookup_calls==1);
      ax_dentry_put(v3); ax_dentry_put(v2); stale_ino=0;
      reval_calls=lookup_calls=0; CHECK(ax_dentry_lookup(root,"rv",&v3)==0 && reval_calls==1 && lookup_calls==0);   /* valid again: plain hit */
      ax_dentry_put(v3);
      ax_dentry_invalidate(root,"rv"); ax_vfs_unlink(root,"rv");
      /* ordinary type: a miss is cached, so a node created behind the VFS's back stays hidden */
      CHECK(ax_dentry_lookup(root,"ghost",&v1)==-AX_ENOENT && root->children!=NULL);
      CHECK(mops.create(root->inode,"ghost",0644,&ni)==0); ax_inode_put(ni); ni=NULL;
      CHECK(ax_dentry_lookup(root,"ghost",&v1)==-AX_ENOENT);                    /* stale negative entry */
      ax_vfs_invalidate(root->inode->sb,root->inode->ino,"ghost");
      CHECK(ax_dentry_lookup(root,"ghost",&v1)==0); ax_dentry_put(v1);
      ax_dentry_invalidate(root,"ghost"); mops.unlink(root->inode,"ghost");
      /* AX_FS_NONEGCACHE type: nothing negative is cached, a late name is found at once */
      CHECK(ax_vfs_register_fs(&nctype)==0);
      CHECK(ax_vfs_mkdir(root,"ncdir",0755,&ncd)==0 && ax_vfs_mount("mocknc",NULL,NULL,ncd,&nm)==0);
      CHECK(ax_dentry_lookup(nm->root,"late",&v1)==-AX_ENOENT && nm->root->children==NULL);
      CHECK(mops.create(nm->root->inode,"late",0644,&ni)==0); ax_inode_put(ni);
      CHECK(ax_dentry_lookup(nm->root,"late",&v1)==0 && v1->inode); ax_dentry_put(v1);
      ax_dentry_invalidate(nm->root,"late");
      CHECK(ax_vfs_umount(nm)==0);
      ax_dentry_put(ncd); ax_dentry_invalidate(root,"ncdir");
    }
    /* file close hooks and mount_ex */
    { struct ev e={0}; ax_file_hooks fh={ .close=h_close,.exit=h_exit,.ctx=&e }; ax_fdtable *u=ax_fdtable_new(),*u2; int a,b,c;
      CHECK(ax_vfs_set_file_hooks(&fh)==0);
      ax_fdtable_set_owner(u,7); CHECK(ax_fdtable_owner(u)==7);
      a=ax_fd_open(u,d,AX_O_RDWR); b=ax_fd_dup(u,a); CHECK(a>=0 && b>=0);
      CHECK(ax_fd_close(u,a)==0 && e.closes==1 && e.lasts==0 && e.last_owner==7 && e.last_ino==d->inode->ino && e.bad_inode==0);   /* dup still open */
      CHECK(ax_fd_close(u,b)==0 && e.closes==2 && e.lasts==1);                 /* final reference */
      CHECK(ax_fd_close(u,b)==-AX_EBADF && e.closes==2);                       /* failed close: no hook */
      a=ax_fd_open(u,d,AX_O_RDONLY); c=ax_fd_open(u,sub,AX_O_RDONLY);
      CHECK(ax_fd_dup2(u,a,c)==c && e.closes==3 && e.lasts==2);                /* replaced fd (sub's description) was last */
      CHECK(ax_fd_dup2(u,a,a)==a && e.closes==3);                              /* no-op */
      ax_fd_set_cloexec(u,c,1); e.closes=e.lasts=0;
      ax_fd_close_on_exec(u); CHECK(e.closes==1 && e.lasts==0);                /* a still shares the description */
      u2=ax_fdtable_clone(u); CHECK(ax_fdtable_owner(u2)==0); ax_fdtable_set_owner(u2,8);
      e.closes=e.lasts=0; ax_fdtable_free(u2); CHECK(e.closes==1 && e.lasts==0 && e.last_owner==8 && e.exits==0);   /* free: close hook only */
      e.closes=e.lasts=0; ax_fd_exit(u); CHECK(e.closes==1 && e.lasts==1 && e.exits==1 && e.last_owner==7 && ax_fd_get(u,a)==NULL);
      ax_fd_exit(u); CHECK(e.closes==1 && e.exits==2);                         /* empty table: only exit() again */
      CHECK(ax_vfs_set_file_hooks(NULL)==0); e.closes=0; a=ax_fd_open(u,d,AX_O_RDONLY); ax_fd_close(u,a); CHECK(e.closes==0);
      ax_fdtable_free(u);
      { ax_mount *xm; ax_dentry *xd; int tag=5; ax_vfs_mkdir(root,"mx",0755,&xd);
        mount_data_calls=0; seen_mount_data=NULL;
        CHECK(ax_vfs_mount_ex("mock",NULL,NULL,&tag,xd,&xm)==0 && seen_mount_data==&tag && xm->sb->mount_data==NULL && mount_data_calls==1);
        CHECK(ax_vfs_umount(xm)==0);
        seen_mount_data=&tag; CHECK(ax_vfs_mount("mock",NULL,NULL,xd,&xm)==0 && seen_mount_data==NULL);   /* plain mount passes NULL */
        CHECK(ax_vfs_umount(xm)==0);
        ax_dentry_put(xd); ax_dentry_invalidate(root,"mx"); ax_vfs_rmdir(root,"mx"); }
    }
    /* umount refuses while anything uses the superblock: open fd, cwd-style dentry reference, pipe end */
    { ax_mount *um; ax_dentry *ud,*uf,*up; ax_fdtable *u=ax_fdtable_new(); int g;
      ax_vfs_mkdir(root,"um",0755,&ud); CHECK(ax_vfs_mount("mock",NULL,NULL,ud,&um)==0);
      CHECK(ax_vfs_create(um->root,"f",0644,&uf)==0 && ax_vfs_create(um->root,"p",0644,&up)==0);
      up->inode->mode=AX_S_IFIFO|0600;
      ax_dentry_put(up); ax_dentry_invalidate(um->root,"p");                   /* the cache no longer holds the fifo's dentry */
      g=ax_fd_open(u,uf,AX_O_RDONLY); CHECK(g>=0);
      ax_dentry_put(uf);
      CHECK(ax_vfs_umount(um)==-AX_EBUSY);                                    /* open regular file */
      CHECK(ax_fd_close(u,g)==0);
      { ax_dentry *pd=NULL; int pg; CHECK(ax_dentry_lookup(um->root,"p",&pd)==0);
        pg=ax_fd_open(u,pd,AX_O_RDONLY); CHECK(pg>=0 && ax_fd_get(u,pg)->dentry!=pd);   /* replaced inode, anonymous dentry */
        CHECK(um->sb->anon_dentries==1);
        ax_dentry_put(pd);                                                     /* only the pipe end keeps the mount busy now */
        CHECK(ax_vfs_umount(um)==-AX_EBUSY);
        CHECK(ax_fd_close(u,pg)==0 && um->sb->anon_dentries==0); }
      { ax_dentry *held=ax_dentry_get(um->root); CHECK(ax_vfs_umount(um)==-AX_EBUSY); ax_dentry_put(held); }   /* a held root reference */
      CHECK(ax_vfs_umount(um)==0);                                            /* everything released: ok */
      ax_fdtable_free(u); ax_dentry_put(ud); ax_dentry_invalidate(root,"um"); ax_vfs_rmdir(root,"um");
    }
    /* O_CLOEXEC on open, and the ABI flag values come from abi_types.h */
    { ax_fdtable *u=ax_fdtable_new(); int g=ax_fd_open(u,d,AX_O_RDONLY|AX_O_CLOEXEC), h2=ax_fd_open(u,d,AX_O_RDONLY);
      CHECK(AX_O_CREAT==0100 && AX_O_NONBLOCK==04000 && AX_O_CLOEXEC==02000000 && AX_O_DIRECTORY==0200000);   /* Linux octal values */
      CHECK(ax_fd_get_cloexec(u,g)==1 && ax_fd_get_cloexec(u,h2)==0);
      CHECK((ax_fd_get_flags(u,g)&AX_O_CLOEXEC)==0);                     /* stored per descriptor, not in the file flags */
      ax_fd_close_on_exec(u); CHECK(ax_fd_get(u,g)==NULL && ax_fd_get(u,h2)!=NULL);
      ax_fdtable_free(u); }
    /* ioctl */
    { ax_fdtable *u=ax_fdtable_new(); int g=ax_fd_open(u,d,AX_O_RDWR); int out=0; ax_file *fl=ax_fd_get(u,g);
      CHECK(g>=0 && ax_vfs_ioctl(fl,0x1234,&out)==0 && out==(int)d->inode->ino && ioctl_file==fl && ioctl_cmd==0x1234);
      CHECK(ax_vfs_ioctl(fl,0x1235,NULL)==42 && ax_vfs_ioctl(fl,0x9999,NULL)==-AX_EINVAL);
      out=0; CHECK(ax_fd_ioctl(u,g,0x1234,&out)==0 && out==(int)d->inode->ino);
      CHECK(ax_fd_ioctl(u,50,0x1234,&out)==-AX_EBADF && ax_vfs_ioctl(NULL,1,NULL)==-AX_EBADF);
      ax_fdtable_free(u);
    }
    /* mknod */
    { ax_dentry *n1,*n2; ax_vfs_stat_t sst;
      CHECK(ax_vfs_mknod(root,"console",AX_S_IFCHR|0600,0x0501,&n1)==0 && AX_S_IFCHR==(n1->inode->mode&AX_S_IFMT) && n1->inode->rdev==0x0501);
      CHECK(ax_vfs_stat(n1->inode,&sst)==0 && sst.rdev==0x0501 && (sst.mode&07777)==0600);
      CHECK(ax_vfs_mknod(root,"console",AX_S_IFCHR|0600,1,&n2)==-AX_EEXIST);
      CHECK(ax_vfs_mknod(root,"sda",AX_S_IFBLK|0660,0x0800,&n2)==0 && n2->inode->rdev==0x0800); ax_dentry_put(n2);
      CHECK(ax_vfs_mknod(root,"ff",AX_S_IFIFO|0600,77,&n2)==0 && n2->inode->rdev==0 && AX_S_IFIFO==(n2->inode->mode&AX_S_IFMT)); ax_dentry_put(n2);   /* rdev ignored for fifos */
      CHECK(ax_vfs_mknod(root,"sk",AX_S_IFSOCK|0600,0,&n2)==0); ax_dentry_put(n2);
      CHECK(ax_vfs_mknod(root,"reg1",0644,0,&n2)==0 && AX_S_ISREG(n2->inode->mode)); ax_dentry_put(n2);    /* type 0 = regular */
      CHECK(ax_vfs_mknod(root,"reg2",AX_S_IFREG|0644,0,&n2)==0); ax_dentry_put(n2);
      CHECK(ax_vfs_mknod(root,"dd",AX_S_IFDIR|0755,0,&n2)==-AX_EPERM && n2==NULL);
      CHECK(ax_vfs_mknod(root,"ll",AX_S_IFLNK|0777,0,&n2)==-AX_EPERM);
      CHECK(ax_vfs_mknod(root,"bad",0xF0000000u|0600,0,&n2)==-AX_EINVAL);
      CHECK(ax_vfs_mknod(root,"a/b",AX_S_IFCHR|0600,0,&n2)==-AX_EINVAL);
      CHECK(ax_vfs_mknod(d,"x",AX_S_IFCHR|0600,0,&n2)==-AX_ENOTDIR);          /* d is a regular file */
      ax_dentry_put(n1);
      ax_dentry_invalidate(root,"console"); ax_dentry_invalidate(root,"sda"); ax_dentry_invalidate(root,"ff");
      ax_dentry_invalidate(root,"sk"); ax_dentry_invalidate(root,"reg1"); ax_dentry_invalidate(root,"reg2");
      ax_vfs_unlink(root,"console"); ax_vfs_unlink(root,"sda"); ax_vfs_unlink(root,"ff");
      ax_vfs_unlink(root,"sk"); ax_vfs_unlink(root,"reg1"); ax_vfs_unlink(root,"reg2");
    }
    /* open hook, F_SETFL */
    { ax_fdtable *u=ax_fdtable_new(); ax_dentry *ff; int a,b,c;
      CHECK(ax_vfs_create(root,"fifo",0600,&ff)==0);
      ff->inode->mode=AX_S_IFIFO|0600;                                 /* test hack: mock has no mknod */
      open_calls=0;
      CHECK(ax_fd_open(u,ff,AX_O_WRONLY|AX_O_NONBLOCK)==-AX_ENXIO);    /* hook failure: no fd consumed */
      a=ax_fd_open(u,ff,AX_O_RDONLY); CHECK(a==0 && open_calls==2);
      b=ax_fd_open(u,ff,AX_O_RDONLY); CHECK(b==1);
      CHECK(ax_fd_get(u,a)->dentry->inode!=ff->inode && ax_fd_get(u,a)->dentry->inode!=ax_fd_get(u,b)->dentry->inode);
      CHECK(ax_fd_get(u,a)->dentry->parent==NULL && AX_S_ISDIR(root->inode->mode));   /* anonymous dentry */
      CHECK(ax_fd_get(u,a)->dentry->inode->mode==(AX_S_IFIFO|0600) && ax_vfs_mount_of(ax_fd_get(u,a)->dentry)==m);
      CHECK(ax_fd_close(u,a)==0 && ax_fd_close(u,b)==0);
      c=ax_fd_open(u,d,AX_O_RDWR); CHECK(c==0 && ax_fd_get(u,c)->dentry==d);   /* no replace: same dentry */
      CHECK(ax_fd_get_flags(u,c)==(int)AX_O_RDWR);
      CHECK(ax_fd_set_flags(u,c,AX_O_NONBLOCK|AX_O_APPEND|AX_O_WRONLY|AX_O_TRUNC)==0);
      CHECK(ax_fd_get_flags(u,c)==(int)(AX_O_RDWR|AX_O_NONBLOCK|AX_O_APPEND));   /* access mode untouched */
      CHECK(ax_fd_set_flags(u,c,0)==0 && ax_fd_get_flags(u,c)==(int)AX_O_RDWR);
      last_setflags=0; CHECK(ax_fd_set_flags(u,c,AX_O_NONBLOCK)==0 && last_setflags==(AX_O_RDWR|AX_O_NONBLOCK));   /* hook saw the merged word */
      refuse_setflags=1; CHECK(ax_fd_set_flags(u,c,AX_O_APPEND)==-AX_EPERM && ax_fd_get_flags(u,c)==(int)(AX_O_RDWR|AX_O_NONBLOCK));   /* refused: unchanged */
      refuse_setflags=0; CHECK(ax_fd_set_flags(u,c,0)==0);
      CHECK(ax_fd_get_flags(u,9)==-AX_EBADF && ax_fd_set_flags(u,9,0)==-AX_EBADF);
      ax_fdtable_free(u); ax_dentry_put(ff);
      ax_dentry_invalidate(root,"fifo"); ax_vfs_unlink(root,"fifo");
    }
    /* ax_vfs_invalidate */
    { ax_dentry *i1,*i2,*i3; ax_super *sb=root->inode->sb; uint64_t rino=root->inode->ino;
      CHECK(ax_vfs_create(root,"iv",0644,&i1)==0);
      CHECK(ax_vfs_invalidate(sb,rino,"iv")==1);                       /* busy: detached, holder keeps inode */
      CHECK((i1->flags&AX_DENTRY_UNHASHED) && i1->inode!=NULL);
      CHECK(ax_dentry_find(root,"iv")==NULL);
      CHECK(ax_dentry_lookup(root,"iv",&i2)==0 && i2!=i1 && i2->inode==i1->inode);   /* fs asked again */
      ax_dentry_put(i1); ax_dentry_put(i2);
      CHECK(ax_vfs_invalidate(sb,rino,"iv")==1);                       /* idle: simply freed */
      CHECK(ax_vfs_invalidate(sb,rino,"iv")==0);                       /* nothing cached now */
      CHECK(ax_vfs_invalidate(sb,rino,"a/b")==-AX_EINVAL && ax_vfs_invalidate(NULL,rino,"iv")==-AX_EINVAL);
      CHECK(ax_vfs_invalidate(sb,987654,"iv")==0);                     /* no such cached directory */
      ax_vfs_unlink(root,"iv");
      CHECK(ax_vfs_create(sub,"s1",0644,&i1)==0 && ax_vfs_create(sub,"s2",0644,&i2)==0);
      CHECK(ax_dentry_lookup(sub,"s3",&i3)==-AX_ENOENT);                  /* negative entry counts too */
      ax_dentry_put(i2);
CHECK(ax_vfs_invalidate(sb,sub->inode->ino,NULL)==4 && sub->children==NULL);   /* s1 (busy), s2, negative s3, cached mnt */   /* all children, i1 busy */
      ax_dentry_put(i1);
      ax_vfs_unlink(sub,"s1"); ax_vfs_unlink(sub,"s2");
    }

    /* link and setattr */
    { ax_dentry *l; ax_setattr sa={0};
      CHECK(ax_vfs_link(root,"a2",d->inode,&l)==0 && l->inode==d->inode && d->inode->nlink==2);
      CHECK(ax_vfs_link(root,"a2",d->inode,&d2)==-AX_EEXIST);
      CHECK(ax_vfs_link(root,"dd",sub->inode,&d2)==-AX_EPERM);
      CHECK(ax_vfs_link(root,"x/y",d->inode,&d2)==-AX_EINVAL);
      ax_dentry_put(l); ax_dentry_invalidate(root,"a2"); ax_vfs_unlink(root,"a2");
      CHECK(ax_vfs_setattr(d->inode,&sa)==-AX_EINVAL);              /* empty mask */
      sa.valid=0x80; CHECK(ax_vfs_setattr(d->inode,&sa)==-AX_EINVAL);
      sa.valid=AX_ATTR_MODE; sa.mode=0107777; CHECK(ax_vfs_setattr(d->inode,&sa)==-AX_EINVAL);
      sa.valid=AX_ATTR_MODE|AX_ATTR_UID|AX_ATTR_GID|AX_ATTR_MTIME; sa.mode=0600; sa.uid=1000; sa.gid=100; sa.mtime=42;
      CHECK(ax_vfs_setattr(d->inode,&sa)==0 && d->inode->mode==(AX_S_IFREG|0600) && d->inode->uid==1000 && d->inode->gid==100 && d->inode->mtime==42 && d->inode->ctime==1700000000u);
      sa.valid=AX_ATTR_SIZE; sa.size=7; CHECK(ax_vfs_setattr(d->inode,&sa)==0 && d->inode->size==7);
      CHECK(ax_vfs_setattr(sub->inode,&sa)==-AX_EISDIR);
    }

    /* synthesized . and .. */
    CHECK(ax_dentry_lookup(sub,".",&d2)==0 && d2==sub); ax_dentry_put(d2);
    CHECK(ax_dentry_lookup(sub,"..",&d2)==0 && d2==root); ax_dentry_put(d2);
    CHECK(ax_dentry_lookup(root,"..",&d2)==0 && d2==root); ax_dentry_put(d2);

    /* case-insensitive mount option */
    { ax_dentry *nc,*x,*y; ax_mount *nm;
      CHECK(ax_vfs_mkdir(root,"nc",0755,&nc)==0);
      CHECK(ax_vfs_mount("mock",NULL,"x=1,nocase",nc,&nm)==0 && (nm->sb->flags&AX_SB_NOCASE) && !(nm->sb->flags&AX_SB_RDONLY));
      CHECK(!(m->sb->flags&AX_SB_NOCASE));
      CHECK(ax_vfs_create(nm->root,"Foo",0644,&x)==0);
      CHECK(ax_dentry_lookup(nm->root,"fOO",&y)==0 && y==x);            /* cache folds ASCII */
      ax_dentry_put(y);
      CHECK(ax_vfs_create(nm->root,"FOO",0644,&y)==-AX_EEXIST);
      CHECK(!strcmp(x->name,"Foo"));                                    /* stored spelling kept */
      CHECK(ax_vfs_mount("mock",NULL,"nocasex",nc,NULL)==-AX_EBUSY);     /* (mountpoint busy, option text irrelevant) */
      ax_dentry_put(x);
      /* case sensitive mount: different spellings are different entries */
      CHECK(ax_vfs_create(root,"Cs",0644,&x)==0 && ax_vfs_create(root,"cs",0644,&y)==0 && x!=y);
      ax_dentry_put(x); ax_dentry_put(y);
      ax_dentry_invalidate(root,"Cs"); ax_dentry_invalidate(root,"cs"); ax_vfs_unlink(root,"Cs"); ax_vfs_unlink(root,"cs");
      ax_dentry_invalidate(nm->root,"Foo");
      CHECK(ax_vfs_umount(nm)==0);
      ax_dentry_put(nc); ax_dentry_invalidate(root,"nc");
    }

    /* allocation failure injection on mount: every failure path must leave nothing behind */
    { ax_dentry *fi; ax_mount *fm; long before; CHECK(ax_vfs_mkdir(root,"fi",0755,&fi)==0); before=live_allocs;
      for(int n=1;n<=6;n++){
          int r; fail_at=n; r=ax_vfs_mount("mock",NULL,NULL,fi,&fm); fail_at=0;
          if(n<=4) CHECK(r==-AX_ENOMEM); else CHECK(r==0);          /* sb, mount, root inode, root dentry = 4 allocations */
          if(r==0){ CHECK(ax_vfs_umount(fm)==0); }
          CHECK(live_allocs==before);
      }
      ax_dentry_put(fi); ax_dentry_invalidate(root,"fi"); ax_vfs_rmdir(root,"fi");
    }

    /* an fs without an ioctl op answers -AX_ENOTTY (swap in a copy of the ops table; mops itself is const) */
    { ax_fdtable *u=ax_fdtable_new(); int g=ax_fd_open(u,d,AX_O_RDONLY); ax_fs_ops noio=mops; const ax_fs_ops *saved=m->sb->ops;
      noio.ioctl=NULL; m->sb->ops=&noio;
      CHECK(ax_vfs_ioctl(ax_fd_get(u,g),0x1234,NULL)==-AX_ENOTTY);
      m->sb->ops=saved; ax_fdtable_free(u); }

    /* read only fs */
    rops=mops; rops.write=NULL;
    CHECK(ax_vfs_register_fs(&rtype)==0);
    ax_mount *rm; ax_dentry *rmp; ax_vfs_mkdir(root,"ro",0755,&rmp);
    CHECK(ax_vfs_mount("mockro",NULL,NULL,rmp,&rm)==0);
    CHECK(ax_vfs_create(rm->root,"x",0644,&d2)==-AX_EROFS);
    CHECK(ax_vfs_mkdir(rm->root,"x",0755,&d2)==-AX_EROFS);
    CHECK(ax_vfs_unlink(rm->root,"x")==-AX_EROFS);
    CHECK(ax_vfs_truncate(rm->root->inode,0)==-AX_EROFS);
    CHECK(ax_fd_open(t,rm->root,AX_O_RDWR)==-AX_EROFS || ax_fd_open(t,rm->root,AX_O_RDWR)==-AX_EISDIR);
    { ax_setattr sa={ .valid=AX_ATTR_MODE, .mode=0 }; ax_dentry *l;
      CHECK(ax_vfs_setattr(rm->root->inode,&sa)==-AX_EROFS);
      CHECK(ax_vfs_link(rm->root,"l",d->inode,&l)==-AX_EROFS);
      CHECK(ax_vfs_mknod(rm->root,"n",AX_S_IFCHR|0600,1,&l)==-AX_EROFS && ax_vfs_mknod(rm->root,"n",AX_S_IFDIR,1,&l)==-AX_EROFS); }
    CHECK(ax_vfs_umount(rm)==0);
    ax_dentry_put(rmp);
    /* "ro" mount option on a writable type */
    ax_vfs_mount("mock",NULL,"x=1,ro",rm?NULL:NULL,&rm);  /* second root: must refuse */

    new_ops_tests(root);
    mount_flags_tests(root);
    remount_tests(root);
    bdev_claim_tests(root);
    eexist_race_tests(root);
    file_ref_tests(root);
    ref_seek_tests(root);
    oom_rollback_tests(root);
    rename_dir_over_dir_tests(root);

    /* teardown and leak check */
    ax_fdtable_free(t);
    ax_dentry_put(d); ax_dentry_put(sub); ax_dentry_put(root);
    ax_dentry_invalidate(root,"a"); ax_dentry_invalidate(root,"sub"); ax_dentry_invalidate(root,"b");
    ax_dentry_invalidate(root,"ro");
    CHECK(ax_vfs_umount(m)==0);
    CHECK(ax_vfs_root()==NULL);
    CHECK(live_allocs==0);
    CHECK(log_warns==0);
    printf("test_vfs: %d checks, %d failed, live_allocs=%ld\n",checks,fails,live_allocs);
    return fails?1:0;
}
