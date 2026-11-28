/* SPDX-License-Identifier: GPL-3.0-only */
#include "vfs_internal.h"
static ax_fs_type *fs_list;
static ax_mount   *mounts;
static ax_mount   *root_mount;
static uint64_t    next_dev = 1;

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
int ax_vfs_mount_ex(const char *fstype, ax_blockdev *bdev, const char *opts, void *fsdata,
                    ax_dentry *mp, ax_mount **out){
    ax_fs_type *t=ax_vfs_find_fs(fstype); ax_super *sb; ax_mount *m; ax_inode *root=NULL; int r;
    if(!t) return -AX_ENODEV;
    if(!(t->flags & AX_FS_NODEV) && !bdev) return -AX_EINVAL;
    if(!t->ops->mount) return -AX_ENOSYS;
    if(mp){
        if(!mp->inode || !AX_S_ISDIR(mp->inode->mode)) return -AX_ENOTDIR;
        if(ax_vfs_mounted_root(mp)){ /* leaks nothing: put the probe reference */
            ax_dentry *x=ax_vfs_mounted_root(mp); ax_dentry_put(x); ax_dentry_put(x); return -AX_EBUSY; }
    } else if(root_mount) return -AX_EBUSY;
    sb=ax_alloc(sizeof *sb); m=ax_alloc(sizeof *m);
    if(!sb||!m){ ax_free(sb); ax_free(m); return -AX_ENOMEM; }
    sb->type=t; sb->ops=t->ops; sb->bdev=bdev; sb->dev=next_dev++;
    { const char *src=(t->flags & AX_FS_NODEV)?t->name:"unknown"; size_t n=ax_strlen_(src); if(n>sizeof sb->source-1) n=sizeof sb->source-1; ax_memcpy_(sb->source,src,n); sb->source[n]=0; }
    if(ax_opt_has_(opts,"ro")) sb->flags|=AX_SB_RDONLY;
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
    if(mp){ size_t n=ax_strlen_(mp->name); if(n>sizeof m->target-1) n=sizeof m->target-1; ax_memcpy_(m->target,mp->name,n); m->target[n]=0; }
    m->next=mounts; mounts=m; if(!mp) root_mount=m;
    if(out) *out=m;
    return 0;
}

ax_mount *ax_vfs_mount_of(const ax_dentry *d){ return d?d->mount:NULL; }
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
