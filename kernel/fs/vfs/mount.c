/* SPDX-License-Identifier: GPL-3.0-only */
#include "vfs_internal.h"
static ax_fs_type *fs_list;
static ax_mount   *mounts;
static ax_mount   *root_mount;
static uint64_t    next_dev = 1;
static uint32_t    next_mount_id = 1;
static ax_vfs_auto_fn auto_resolver;

int ax_vfs_register_fs(ax_fs_type *t){
    if(!t||!t->name||!t->ops) return -AX_EINVAL;
    if(ax_vfs_find_fs(t->name)) return -AX_EEXIST;
    t->next=fs_list; fs_list=t; return 0;
}
ax_fs_type *ax_vfs_find_fs(const char *name){
    for(ax_fs_type *t=fs_list;t;t=t->next) if(ax_streq_(t->name,name)) return t;
    return NULL;
}

int ax_vfs_mount(const char *fstype, ax_blockdev *bdev, const char *opts,
                 ax_dentry *mp, ax_mount **out){
    return ax_vfs_mount_ex(fstype,bdev,opts,NULL,mp,out);
}
/* ---- generic mount option tokens -> per-mount flags ---- */
static int tok_eq_(const char *t,size_t n,const char *k){
    size_t i=0; while(i<n && k[i] && t[i]==k[i]) i++;
    return i==n && !k[i];
}
/* Applies one generic token to *fl; returns 1 if it was one, 0 if it belongs to the driver. */
static int generic_token_(const char *t,size_t n,uint32_t *fl){
    static const struct { const char *name; uint32_t set, clr; } tab[]={
        {"ro",AX_MS_RDONLY,0},{"rw",0,AX_MS_RDONLY},{"nosuid",AX_MS_NOSUID,0},{"suid",0,AX_MS_NOSUID},
        {"nodev",AX_MS_NODEV,0},{"dev",0,AX_MS_NODEV},{"noexec",AX_MS_NOEXEC,0},{"exec",0,AX_MS_NOEXEC},
        {"noatime",AX_MS_NOATIME,0},{"atime",0,AX_MS_NOATIME|AX_MS_STRICTATIME},
        {"nodiratime",AX_MS_NODIRATIME,0},{"relatime",AX_MS_RELATIME,AX_MS_STRICTATIME},
        {"norelatime",0,AX_MS_RELATIME},{"strictatime",AX_MS_STRICTATIME,AX_MS_RELATIME},
        {"nosymfollow",AX_MS_NOSYMFOLLOW,0},{"sync",AX_MS_SYNCHRONOUS,0},{"async",0,AX_MS_SYNCHRONOUS},
        {"dirsync",AX_MS_DIRSYNC,0},{"mand",AX_MS_MANDLOCK,0},{"nomand",0,AX_MS_MANDLOCK},
    };
    for(size_t i=0;i<sizeof tab/sizeof tab[0];i++) if(tok_eq_(t,n,tab[i].name)){ *fl&=~tab[i].clr; *fl|=tab[i].set; return 1; }
    return 0;
}
int ax_vfs_opt_is_generic(const char *tok,size_t len){ uint32_t fl=0; return generic_token_(tok,len,&fl); }
static void parse_opts_(const char *opts,uint32_t *fl,char *rest){
    size_t used=0; rest[0]=0; *fl=0;
    for(const char *p=opts;p&&*p;){
        size_t n=0; while(p[n] && p[n]!=',') n++;
        if(n && !generic_token_(p,n,fl) && used+n+(used?1:0)<AX_VFS_OPTS_MAX){
            if(used) rest[used++]=',';
            ax_memcpy_(rest+used,p,n); used+=n; rest[used]=0;
        }
        p+=n; if(*p==',') p++;
    }
}
uint32_t ax_vfs_mount_flags(const ax_mount *m){
    if(!m) return 0;
    return m->flags | (ax_sb_rdonly_(m->sb)?AX_MS_RDONLY:0u);
}
static ax_vfs_bdev_overlap_fn bdev_overlap;
int ax_vfs_set_bdev_overlap(ax_vfs_bdev_overlap_fn fn){
    if(!fn){ bdev_overlap=NULL; return 0; }
    if(bdev_overlap) return -AX_EBUSY;
    bdev_overlap=fn; return 0;
}
/* the same storage: identical pointer, or the registry says they overlap */
static int bdev_same_(const ax_blockdev *a,const ax_blockdev *b){
    if(!a||!b) return 0;
    return a==b || (bdev_overlap && bdev_overlap(a,b));
}
int ax_vfs_bdev_claim(const ax_blockdev *bd){
    int c=0;
    if(!bd) return 0;
    for(ax_mount *x=mounts;x;x=x->next) if(bdev_same_(x->sb->bdev,bd)){ if(!ax_sb_rdonly_(x->sb)) return 2; c=1; }
    return c;
}
/* Is another mount holding the same device as m? */
static int bdev_shared_(const ax_mount *m){
    if(!m->sb->bdev) return 0;
    for(ax_mount *x=mounts;x;x=x->next) if(x!=m && bdev_same_(x->sb->bdev,m->sb->bdev)) return 1;
    return 0;
}
int ax_vfs_mount_set_flags(ax_mount *m,uint32_t f){
    if(!m) return -AX_EINVAL;
    if(f & ~(uint32_t)AX_VFS_MS_MASK) return -AX_EINVAL;
    if((f&AX_MS_RDONLY) && !(m->flags&AX_MS_RDONLY)){
        if(!ax_sb_rdonly_(m->sb) && m->sb->ops->sync) m->sb->ops->sync(m->sb);
        m->sb->flags|=AX_SB_RDONLY;
    } else if(!(f&AX_MS_RDONLY) && (m->flags&AX_MS_RDONLY)){
        if(m->sb->type->flags & AX_FS_RDONLY) return -AX_EROFS;
        if(bdev_shared_(m)) return -AX_EBUSY;
        m->sb->flags&=~AX_SB_RDONLY;
    }
    m->flags=f;
    return 0;
}
static int ax_memeq_(const char *a,const char *b,size_t n){ while(n--) if(*a++!=*b++) return 0; return 1; }
/* Merge driver option tokens into the stored text by key ("size=1m" replaces an earlier "size=..."; a token
 * without '=' is replaced by an equal token).  Returns 0, or -AX_ENOSPC if the result would not fit (the
 * text is then unchanged). */
static int merge_opts_(char *dst,const char *add){
    char out[AX_VFS_OPTS_MAX]; size_t used=0; out[0]=0;
    /* existing tokens not overridden */
    for(const char *p=dst;*p;){
        size_t n=0,k=0; while(p[n] && p[n]!=',') n++;
        while(k<n && p[k]!='=') k++;
        int over=0;
        for(const char *q=add;*q;){
            size_t m=0,kk=0; while(q[m] && q[m]!=',') m++;
            while(kk<m && q[kk]!='=') kk++;
            if(m && kk==k && ax_memeq_(p,q,k) && (kk<m)==(k<n)) over=1;
            q+=m; if(*q==',') q++;
        }
        if(!over){
            if(used+n+(used?1:0)>=AX_VFS_OPTS_MAX) return -AX_ENOSPC;
            if(used){ out[used++]=','; }
            ax_memcpy_(out+used,p,n); used+=n; out[used]=0;
        }
        p+=n; if(*p==',') p++;
    }
    for(const char *q=add;*q;){
        size_t m=0; while(q[m] && q[m]!=',') m++;
        if(m){
            if(used+m+(used?1:0)>=AX_VFS_OPTS_MAX) return -AX_ENOSPC;
            if(used){ out[used++]=','; }
            ax_memcpy_(out+used,q,m); used+=m; out[used]=0;
        }
        q+=m; if(*q==',') q++;
    }
    ax_memcpy_(dst,out,used+1);
    return 0;
}
int ax_vfs_remount(ax_mount *m,uint32_t f,const char *opts){
    uint32_t junk; char rest[AX_VFS_OPTS_MAX]; char merged[AX_VFS_OPTS_MAX]; int r;
    if(!m) return -AX_EINVAL;
    if(f & ~(uint32_t)AX_VFS_MS_MASK) return -AX_EINVAL;
    if(!(f&AX_MS_RDONLY) && (m->flags&AX_MS_RDONLY)){
        if(m->sb->type->flags & AX_FS_RDONLY) return -AX_EROFS;
        if(bdev_shared_(m)) return -AX_EBUSY;            /* before the driver is asked to change anything */
    }
    parse_opts_(opts,&junk,rest);
    ax_memcpy_(merged,m->opts,ax_strlen_(m->opts)+1);
    if(rest[0]){
        if(!m->sb->ops->remount) return -AX_EINVAL;
        if((r=merge_opts_(merged,rest))!=0) return r;       /* text would not fit: refuse before changing anything */
        if((r=m->sb->ops->remount(m->sb,rest))!=0) return r;
        ax_memcpy_(m->opts,merged,ax_strlen_(merged)+1);
    }
    return ax_vfs_mount_set_flags(m,f);                      /* cannot fail now: EINVAL and EROFS were checked above */
}
int ax_vfs_mount_set_devno(ax_mount *m,uint64_t dev){
    if(!m || !dev) return -AX_EINVAL;
    /* a mount of the same storage (same ax_blockdev or an alias by the overlap hook: read-only sharing, see the
     * claim) shares the number, as on Linux; a different device may not take it */
    for(ax_mount *x=mounts;x;x=x->next) if(x!=m && x->sb->dev==dev && !bdev_same_(x->sb->bdev,m->sb->bdev)) return -AX_EBUSY;
    m->sb->dev=dev; return 0;
}

int ax_vfs_set_auto_resolver(ax_vfs_auto_fn fn){
    if(!fn){ auto_resolver=NULL; return 0; }
    if(auto_resolver) return -AX_EBUSY;
    auto_resolver=fn; return 0;
}
/* "auto": ask the resolver for candidate driver names and mount the first that takes the device. */
static int mount_auto_(ax_blockdev *bdev,const char *opts,void *fsdata,ax_dentry *mp,ax_mount **out){
    ax_vfs_auto_result *res; int r=-AX_ENODEV;
    if(!auto_resolver) return -AX_ENODEV;
    res=ax_alloc(sizeof *res); if(!res) return -AX_ENOMEM;
    r=auto_resolver(bdev,opts,res);
    if(r){ ax_free(res); return r; }
    res->opts[sizeof res->opts-1]=0;
    r=-AX_ENODEV;
    for(int i=0;i<AX_VFS_AUTO_MAX && res->types[i];i++){
        if(ax_streq_(res->types[i],"auto")) continue;
        r=ax_vfs_mount_ex(res->types[i],bdev,res->opts,fsdata,mp,out);
        if(r!=-AX_ENODEV) break;               /* only "not registered" or "not mine" falls through */
    }
    ax_free(res);
    return r;
}
int ax_vfs_mount_ex(const char *fstype, ax_blockdev *bdev, const char *opts, void *fsdata,
                    ax_dentry *mp, ax_mount **out){
    ax_fs_type *t=ax_vfs_find_fs(fstype); ax_super *sb; ax_mount *m; ax_inode *root=NULL; int r; uint32_t mflags; char mopts[AX_VFS_OPTS_MAX];
    if(!t && ax_streq_(fstype,"auto")) return mount_auto_(bdev,opts,fsdata,mp,out);
    if(!t) return -AX_ENODEV;
    if(!(t->flags & AX_FS_NODEV) && !bdev) return -AX_EINVAL;
    if(!t->ops->mount) return -AX_ENOSYS;
    if(mp){
        if(!mp->inode || !AX_S_ISDIR(mp->inode->mode)) return -AX_ENOTDIR;
        if(ax_vfs_mounted_root(mp)){ /* leaks nothing: put the probe reference */
            ax_dentry *x=ax_vfs_mounted_root(mp); ax_dentry_put(x); ax_dentry_put(x); return -AX_EBUSY; }
    } else if(root_mount) return -AX_EBUSY;
    if(bdev){   /* the claim: share a device only when both sides are read-only */
        uint32_t want; char junk[AX_VFS_OPTS_MAX];
        parse_opts_(opts,&want,junk);
        if(!(want&AX_MS_RDONLY) && !(t->flags&AX_FS_RDONLY)) { if(ax_vfs_bdev_claim(bdev)) return -AX_EBUSY; }
        else if(ax_vfs_bdev_claim(bdev)==2) return -AX_EBUSY;
    }
    sb=ax_alloc(sizeof *sb); m=ax_alloc(sizeof *m);
    if(!sb||!m){ ax_free(sb); ax_free(m); return -AX_ENOMEM; }
    sb->type=t; sb->ops=t->ops; sb->bdev=bdev; sb->dev=next_dev++;
    { const char *src=(t->flags & AX_FS_NODEV)?t->name:"unknown"; size_t n=ax_strlen_(src); if(n>sizeof sb->source-1) n=sizeof sb->source-1; ax_memcpy_(sb->source,src,n); sb->source[n]=0; }
    parse_opts_(opts,&mflags,mopts);
    if(mflags&AX_MS_RDONLY) sb->flags|=AX_SB_RDONLY;
    if(ax_opt_has_(opts,"nocase")) sb->flags|=AX_SB_NOCASE;
    sb->mount_data=fsdata;
    r=t->ops->mount(bdev,opts,sb,&root);
    sb->mount_data=NULL;
    if(r){ ax_free(sb); ax_free(m); return r; }
    if(!root){ ax_free(sb); ax_free(m); return -AX_EIO; }
    sb->root=root;                                 /* takes over fs's reference */
    m->sb=sb; m->mountpoint=mp?ax_dentry_get(mp):NULL;
    m->parent=mp?ax_vfs_mount_of(mp):NULL;
    m->root=ax_dentry_new(NULL,"",ax_inode_get(root));   /* root keeps 1 ref as sb->root */
    if(!m->root){
        ax_inode_put(root);          /* the extra reference ax_inode_get took for the dentry */
        ax_inode_put(root);          /* sb->root's reference; runs ops->release */
        if(t->ops->unmount) t->ops->unmount(sb);
        if(m->mountpoint) ax_dentry_put(m->mountpoint);
        ax_free(sb); ax_free(m);
        return -AX_ENOMEM;
    }
    m->root->mount=m;
    m->id=next_mount_id++;
    m->flags=mflags; ax_memcpy_(m->opts,mopts,ax_strlen_(mopts)+1);
    if(mp){ size_t n=ax_strlen_(mp->name); if(n>sizeof m->target-1) n=sizeof m->target-1; ax_memcpy_(m->target,mp->name,n); m->target[n]=0; }
    m->next=mounts; mounts=m; if(!mp) root_mount=m;
    if(out) *out=m;
    return 0;
}

ax_mount *ax_vfs_mount_of(const ax_dentry *d){ return d?d->mount:NULL; }
ax_mount *ax_vfs_mount_of_sb(const ax_super *sb){
    for(ax_mount *m=mounts;m;m=m->next) if(m->sb==sb) return m;   /* list is newest first */
    return NULL;
}
ax_dentry *ax_vfs_root(void){ return root_mount?ax_dentry_get(root_mount->root):NULL; }
ax_dentry *ax_vfs_mounted_root(ax_dentry *d){
    for(ax_mount *m=mounts;m;m=m->next) if(m->mountpoint==d) return ax_dentry_get(m->root);
    return NULL;
}

int ax_vfs_umount(ax_mount *m){
    ax_mount **pp; ax_super *sb;
    if(!m) return -AX_EINVAL;
    for(ax_mount *x=mounts;x;x=x->next) if(x->parent==m) return -AX_EBUSY;
    ax_dentry_prune_(m->root);
    if(m->root->refcount!=1 || m->root->children || m->sb->anon_dentries) return -AX_EBUSY;
    sb=m->sb;
    for(pp=&mounts;*pp;pp=&(*pp)->next) if(*pp==m){ *pp=m->next; break; }
    if(m==root_mount) root_mount=NULL;
    if(sb->ops->sync && !ax_sb_rdonly_(sb)) sb->ops->sync(sb);
    ax_dentry_put(m->root);        /* drops the dentry's inode reference */
    ax_inode_put(sb->root);        /* drops the superblock's reference; release runs */
    if(sb->ops->unmount) sb->ops->unmount(sb);
    if(sb->open_inodes) ax_log(AX_LOG_WARN,"umount %s: %u inode(s) leaked by the filesystem",sb->type->name,(unsigned)sb->open_inodes);
    if(m->mountpoint) ax_dentry_put(m->mountpoint);
    ax_free(sb); ax_free(m);
    return 0;
}
int ax_vfs_sync_all(void){
    int worst=0;
    for(ax_mount *m=mounts;m;m=m->next)
        if(m->sb->ops->sync && !ax_sb_rdonly_(m->sb)){ int r=m->sb->ops->sync(m->sb); if(r) worst=r; }
    return worst;
}

void ax_vfs_mount_set_source(ax_mount *m,const char *source){
    size_t n; if(!m||!source) return;
    n=ax_strlen_(source); if(n>sizeof m->sb->source-1) n=sizeof m->sb->source-1;
    ax_memcpy_(m->sb->source,source,n); m->sb->source[n]=0;
}

/* Absolute path of a mountpoint dentry: walk up to its mount root, then continue from that
 * mount's own mountpoint, until the absolute root. Writes into the end of buf. */
static const char *path_of_(ax_dentry *d,char *buf,size_t cap){
    size_t pos=cap-1; buf[pos]=0;
    while(d){
        while(d->parent){
            size_t n=ax_strlen_(d->name);
            if(pos<n+1) return NULL;
            pos-=n; ax_memcpy_(buf+pos,d->name,n); buf[--pos]='/';
            d=d->parent;
        }
        d=(d->mount && d->mount->mountpoint)?d->mount->mountpoint:NULL;
    }
    if(pos==cap-1) buf[--pos]='/';
    return buf+pos;
}
static int iter_(ax_mount *m,ax_mount_cb cb,void *ctx,char *buf){
    ax_mount_info mi; int r; const char *p;
    if(!m) return 0;
    if((r=iter_(m->next,cb,ctx,buf))) return r;          /* list is newest first: recurse to the oldest */
    p=m->mountpoint?path_of_(m->mountpoint,buf,AX_PATH_MAX):"/";
    mi.path=p?p:"?"; mi.fstype=m->sb->type->name; mi.source=m->sb->source;
    mi.flags=m->sb->flags|(ax_sb_rdonly_(m->sb)?AX_SB_RDONLY:0u); mi.dev=m->sb->dev;
    mi.id=m->id; mi.parent_id=m->parent?m->parent->id:m->id; mi.root="/"; mi.mount=m; mi.mnt_flags=ax_vfs_mount_flags(m); mi.opts=m->opts;
    return cb(&mi,ctx);
}
int ax_mount_iter(ax_mount_cb cb,void *ctx){
    char *buf; int r;
    if(!cb) return -AX_EINVAL;
    buf=ax_alloc(AX_PATH_MAX); if(!buf) return -AX_ENOMEM;
    r=iter_(mounts,cb,ctx,buf);
    ax_free(buf); return r;
}

/* ax_vfs_invalidate: depth first over the cached tree of every mount of sb. */
static int inval_walk_(ax_dentry *d,ax_super *sb,uint64_t pino,const char *name){
    int n=0; ax_dentry *c;
    if(d->inode && d->inode->sb==sb && d->inode->ino==pino && AX_S_ISDIR(d->inode->mode)){
        if(name){
            if((c=ax_dentry_find(d,name))){ ax_dentry_put(c); ax_dentry_invalidate(d,name); n++; }
        } else {
            while(d->children){
                char nm[AX_NAME_MAX+1]; ax_memcpy_(nm,d->children->name,ax_strlen_(d->children->name)+1);
                ax_dentry_invalidate(d,nm); n++;
            }
        }
    }
    for(c=d->children;c;c=c->next_sibling) n+=inval_walk_(c,sb,pino,name);
    return n;
}
int ax_vfs_invalidate(ax_super *sb,uint64_t parent_ino,const char *name){
    int n=0;
    if(!sb) return -AX_EINVAL;
    if(name && ax_name_ok_(name)) return -AX_EINVAL;
    for(ax_mount *m=mounts;m;m=m->next) if(m->sb==sb) n+=inval_walk_(m->root,sb,parent_ino,name);
    return n;
}
