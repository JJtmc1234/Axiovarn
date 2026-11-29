/* SPDX-License-Identifier: GPL-3.0-only */
#include "vfs_internal.h"
#define OPS(i) ((i)->sb->ops)
#define NEED(i,op) do{ if(!(i)||!OPS(i)->op) return -AX_ENOSYS; }while(0)
#define WNEED(i,op) do{ if(!(i)) return -AX_EINVAL; if(ax_sb_rdonly_((i)->sb)) return -AX_EROFS; if(!OPS(i)->op) return -AX_ENOSYS; }while(0)

int ax_vfs_lookup(ax_inode *d,const char *n,ax_inode **o){
    int r; *o=NULL; NEED(d,lookup);
    if(!AX_S_ISDIR(d->mode)) return -AX_ENOTDIR;
    if((r=ax_name_ok_(n))) return r;
    return OPS(d)->lookup(d,n,o);
}
int64_t ax_vfs_read(ax_inode *i,uint64_t off,void *b,size_t n){
    NEED(i,read); if(AX_S_ISDIR(i->mode)) return -AX_EISDIR;
    if(off+n<off) return -AX_EOVERFLOW;
    return OPS(i)->read(i,off,b,n);
}
int64_t ax_vfs_write(ax_inode *i,uint64_t off,const void *b,size_t n){
    WNEED(i,write); if(AX_S_ISDIR(i->mode)) return -AX_EISDIR;
    if(off+n<off) return -AX_EOVERFLOW;
    return OPS(i)->write(i,off,b,n);
}
int ax_vfs_readdir(ax_inode *d,uint64_t *c,ax_dirent *o){
    NEED(d,readdir); if(!AX_S_ISDIR(d->mode)) return -AX_ENOTDIR;
    return OPS(d)->readdir(d,c,o);
}
/* create/mkdir/symlink share one shape */
static int mk_(ax_dentry *dir,const char *name,int kind,uint32_t mode,const char *target,uint64_t rdev,ax_dentry **out){
    ax_inode *ni=NULL,*di; ax_dentry *old,*nd; int r;
    if(out) *out=NULL;
    if(!dir||!dir->inode) return -AX_EINVAL;
    di=dir->inode;
    if(ax_sb_rdonly_(di->sb)) return -AX_EROFS;
    if(!AX_S_ISDIR(di->mode)) return -AX_ENOTDIR;
    if((r=ax_name_ok_(name))) return r;
    if(kind==0){ if(!OPS(di)->create) return -AX_ENOSYS; }
    else if(kind==1){ if(!OPS(di)->mkdir) return -AX_ENOSYS; }
    else if(kind==2){ if(!OPS(di)->symlink) return -AX_ENOSYS; }
    else if(!OPS(di)->mknod) return -AX_ENOSYS;
    if((old=ax_dentry_find(dir,name))){          /* positive cached entry => exists */
        int exists=old->inode!=NULL; ax_dentry_put(old);
        if(exists) return -AX_EEXIST;
    }
    if(kind==0) r=OPS(di)->create(di,name,mode,&ni);
    else if(kind==1) r=OPS(di)->mkdir(di,name,mode,&ni);
    else if(kind==2){ if(!target) return -AX_EINVAL; r=OPS(di)->symlink(di,name,target,&ni); }
    else r=OPS(di)->mknod(di,name,mode,rdev,&ni);
    if(r){
        if(r==-AX_EEXIST) ax_dentry_invalidate(dir,name);   /* lost a race: the name exists now, forget any negative entry so a retry finds it */
        return r;
    }
    ax_dentry_invalidate(dir,name);              /* drop any negative entry */
    nd=ax_dentry_new(dir,name,ni);
    if(!nd){                                     /* undo, so a failed call leaves no entry behind */
        if(kind==1){ if(OPS(di)->rmdir) (void)OPS(di)->rmdir(di,name); }
        else if(OPS(di)->unlink) (void)OPS(di)->unlink(di,name);
        ax_inode_put(ni); return -AX_ENOMEM;
    }
    nd->flags|=AX_DENTRY_CACHED;
    if(out) ax_dentry_get(nd); /* caller's reference */
    else { /* cache keeps it */ }
    if(out) *out=nd;
    return 0;
}
int ax_vfs_create(ax_dentry *d,const char *n,uint32_t m,ax_dentry **o){ return mk_(d,n,0,m,NULL,0,o); }
int ax_vfs_mkdir (ax_dentry *d,const char *n,uint32_t m,ax_dentry **o){ return mk_(d,n,1,m,NULL,0,o); }
int ax_vfs_symlink(ax_dentry *d,const char *n,const char *t,ax_dentry **o){ return mk_(d,n,2,0,t,0,o); }

static int rm_(ax_dentry *dir,const char *name,int isdir){
    int r; ax_dentry *c=NULL; ax_inode *di;
    if(!dir||!dir->inode) return -AX_EINVAL;
    di=dir->inode;
    if(ax_sb_rdonly_(di->sb)) return -AX_EROFS;
    if(!(isdir?OPS(di)->rmdir:OPS(di)->unlink)) return -AX_ENOSYS;
    if((r=ax_name_ok_(name))) return r;
    r=ax_dentry_lookup(dir,name,&c);
    if(r) return r;
    if(ax_vfs_mounted_root(c)){ ax_dentry *x=ax_vfs_mounted_root(c); ax_dentry_put(x); ax_dentry_put(x); ax_dentry_put(c); return -AX_EBUSY; }
    if(isdir && !AX_S_ISDIR(c->inode->mode)) r=-AX_ENOTDIR;
    else if(!isdir && AX_S_ISDIR(c->inode->mode)) r=-AX_EISDIR;
    ax_dentry_put(c);
    if(r) return r;
    r=isdir?OPS(di)->rmdir(di,name):OPS(di)->unlink(di,name);
    if(!r) ax_dentry_invalidate(dir,name);
    return r;
}
int ax_vfs_unlink(ax_dentry *d,const char *n){ return rm_(d,n,0); }
int ax_vfs_rmdir (ax_dentry *d,const char *n){ return rm_(d,n,1); }

int ax_vfs_rename(ax_dentry *od,const char *on,ax_dentry *nd,const char *nn){
    int r;
    if(!od||!nd||!od->inode||!nd->inode) return -AX_EINVAL;
    if(od->inode->sb!=nd->inode->sb) return -AX_EXDEV;
    if(ax_sb_rdonly_(od->inode->sb)) return -AX_EROFS;
    if(!OPS(od->inode)->rename) return -AX_ENOSYS;
    if((r=ax_name_ok_(on))||(r=ax_name_ok_(nn))) return r;
    r=OPS(od->inode)->rename(od->inode,on,nd->inode,nn);
    if(!r){ ax_dentry_invalidate(od,on); ax_dentry_invalidate(nd,nn); }
    return r;
}
int64_t ax_vfs_readlink(ax_inode *i,char *b,size_t n){
    NEED(i,readlink); if(!AX_S_ISLNK(i->mode)) return -AX_EINVAL; return OPS(i)->readlink(i,b,n);
}
int ax_vfs_truncate(ax_inode *i,uint64_t sz){
    WNEED(i,truncate); if(AX_S_ISDIR(i->mode)) return -AX_EISDIR;
    return OPS(i)->truncate(i,sz);
}
int ax_vfs_stat(ax_inode *i,ax_vfs_stat_t *o){
    int r; if(!i||!o) return -AX_EINVAL;
    if(OPS(i)->stat){ r=OPS(i)->stat(i,o); if(r) return r; }
    else { o->ino=i->ino; o->mode=i->mode; o->nlink=i->nlink; o->uid=i->uid; o->gid=i->gid;
           o->rdev=i->rdev; o->size=i->size; o->atime=i->atime; o->mtime=i->mtime; o->ctime=i->ctime; }
    o->dev=i->sb->dev;
    return 0;
}

int ax_vfs_link(ax_dentry *dir,const char *name,ax_inode *tgt,ax_dentry **out){
    ax_inode *di; ax_dentry *old,*nd; int r;
    if(out) *out=NULL;
    if(!dir||!dir->inode||!tgt) return -AX_EINVAL;
    di=dir->inode;
    if(ax_sb_rdonly_(di->sb)) return -AX_EROFS;
    if(!AX_S_ISDIR(di->mode)) return -AX_ENOTDIR;
    if(di->sb!=tgt->sb) return -AX_EXDEV;
    if(AX_S_ISDIR(tgt->mode)) return -AX_EPERM;
    if(!OPS(di)->link) return -AX_ENOSYS;
    if((r=ax_name_ok_(name))) return r;
    if((old=ax_dentry_find(dir,name))){ int ex=old->inode!=NULL; ax_dentry_put(old); if(ex) return -AX_EEXIST; }
    if((r=OPS(di)->link(di,name,tgt))){
        if(r==-AX_EEXIST) ax_dentry_invalidate(dir,name);   /* see mk_ */
        return r;
    }
    ax_dentry_invalidate(dir,name);                 /* drop a negative entry */
    nd=ax_dentry_new(dir,name,ax_inode_get(tgt));
    if(!nd){                                         /* undo the link: a failed call changes nothing */
        ax_inode_put(tgt);
        if(OPS(di)->unlink) (void)OPS(di)->unlink(di,name);
        return -AX_ENOMEM;
    }
    nd->flags|=AX_DENTRY_CACHED;
    if(out) *out=ax_dentry_get(nd);
    return 0;
}
int ax_vfs_setattr(ax_inode *i,const ax_setattr *a){
    uint32_t known=AX_ATTR_MODE|AX_ATTR_UID|AX_ATTR_GID|AX_ATTR_SIZE|AX_ATTR_ATIME|AX_ATTR_MTIME;
    uint32_t rest; int r;
    if(!i||!a) return -AX_EINVAL;
    if(ax_sb_rdonly_(i->sb)) return -AX_EROFS;
    if(!a->valid || (a->valid & ~known)) return -AX_EINVAL;
    if((a->valid&AX_ATTR_MODE) && (a->mode & ~07777u)) return -AX_EINVAL;
    rest=a->valid & ~AX_ATTR_SIZE;
    if(rest && !OPS(i)->setattr) return -AX_ENOSYS;
    if(a->valid&AX_ATTR_SIZE){ if((r=ax_vfs_truncate(i,a->size))) return r; }
    if(rest){ ax_setattr c=*a; c.valid=rest; return OPS(i)->setattr(i,&c); }
    return 0;
}

int ax_vfs_mknod(ax_dentry *dir,const char *name,uint32_t mode,uint64_t rdev,ax_dentry **out){
    uint32_t type=mode&AX_S_IFMT;
    if(out) *out=NULL;
    if(!dir||!dir->inode) return -AX_EINVAL;
    if(ax_sb_rdonly_(dir->inode->sb)) return -AX_EROFS;
    if(mode & ~(AX_S_IFMT|07777u)) return -AX_EINVAL;
    if(type==0) mode|=AX_S_IFREG, type=AX_S_IFREG;
    if(type!=AX_S_IFCHR && type!=AX_S_IFBLK && type!=AX_S_IFIFO && type!=AX_S_IFSOCK && type!=AX_S_IFREG) return -AX_EPERM;
    if(type!=AX_S_IFCHR && type!=AX_S_IFBLK) rdev=0;
    return mk_(dir,name,3,mode,NULL,rdev,out);
}

int ax_vfs_ioctl(ax_file *f,unsigned long cmd,void *karg){
    ax_inode *i;
    if(!f||!f->dentry||!f->dentry->inode) return -AX_EBADF;
    i=f->dentry->inode;
    if(!OPS(i)->ioctl) return -AX_ENOTTY;
    return OPS(i)->ioctl(i,f,cmd,karg);
}

/* ---- poll, fallocate, statfs --------------------------------------------------------------- */
void ax_poll_wait(struct ax_poll_table *pt,void *chan){
    if(!pt||!chan) return;
    for(unsigned i=0;i<pt->n;i++) if(pt->chan[i]==chan) return;
    if(pt->n>=AX_POLL_MAX_CHANS){ pt->overflow=1; return; }
    pt->chan[pt->n++]=chan;
}
unsigned ax_vfs_poll(ax_file *f,unsigned events,struct ax_poll_table *pt){
    ax_inode *i; unsigned acc,r=0;
    if(!f||!f->dentry||!f->dentry->inode) return AX_POLLNVAL;
    i=f->dentry->inode;
    if(OPS(i)->poll) return OPS(i)->poll(i,f,events,pt);
    acc=f->flags&AX_VFS_O_ACCMODE;
    if(acc!=AX_O_WRONLY) r|=events&(AX_POLLIN|AX_POLLRDNORM);
    if(acc!=AX_O_RDONLY) r|=events&(AX_POLLOUT|AX_POLLWRNORM);
    return r;
}
int ax_vfs_fallocate(ax_file *f,int mode,uint64_t off,uint64_t len){
    ax_inode *i;
    if(!f||!f->dentry||!f->dentry->inode) return -AX_EBADF;
    i=f->dentry->inode;
    if((f->flags&AX_VFS_O_ACCMODE)==AX_O_RDONLY) return -AX_EBADF;
    if(ax_sb_rdonly_(i->sb)) return -AX_EROFS;
    if(!AX_S_ISREG(i->mode)) return -AX_ENODEV;
    if(!OPS(i)->fallocate) return -AX_ENOSYS;
    return OPS(i)->fallocate(i,mode,off,len);
}
int ax_vfs_statfs(ax_super *sb,struct ax_statfs *out){
    unsigned char *p; int r;
    if(!sb||!out) return -AX_EINVAL;
    if(!sb->ops->statfs) return -AX_ENOSYS;
    p=(unsigned char *)out; for(size_t k=0;k<sizeof *out;k++) p[k]=0;
    if((r=sb->ops->statfs(sb,out))) return r;
    out->f_fsid.val[0]=(int32_t)(uint32_t)(sb->dev & 0xffffffffu);
    out->f_fsid.val[1]=(int32_t)(uint32_t)(sb->dev >> 32);
    out->f_flags=ax_sb_rdonly_(sb)?AX_ST_RDONLY:0;
    return 0;
}
