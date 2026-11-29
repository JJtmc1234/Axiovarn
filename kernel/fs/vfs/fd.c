/* SPDX-License-Identifier: GPL-3.0-only */
#include "vfs_internal.h"
ax_fdtable *ax_fdtable_new(void){ return ax_alloc(sizeof(ax_fdtable)); }
static ax_file_hooks hooks_;
static void file_put_(ax_file *f){
    if(!f) return;
    if(--f->refcount==0){ ax_dentry_put(f->dentry); ax_free(f); }
}
/* One descriptor goes away: tell the hook first (the file is still intact), then drop the ref. */
static void close_slot_(const ax_fdtable *t,ax_file *f){
    if(!f) return;
    if(hooks_.close) hooks_.close(hooks_.ctx,t->owner,f,f->refcount==1);
    file_put_(f);
}
ax_file *ax_file_get(ax_file *f){ if(f) f->refcount++; return f; }
void ax_file_put(ax_file *f){
    if(!f) return;
    if(f->refcount==0) ax_panic("ax_file_put: refcount underflow");
    if(f->refcount==1 && hooks_.close) hooks_.close(hooks_.ctx,0,f,1);   /* last reference: the last-close path, no owning process */
    file_put_(f);
}
int ax_vfs_set_file_hooks(const ax_file_hooks *h){ if(h) hooks_=*h; else hooks_=(ax_file_hooks){0}; return 0; }
void ax_fdtable_set_owner(ax_fdtable *t,uint64_t o){ if(t) t->owner=o; }
uint64_t ax_fdtable_owner(const ax_fdtable *t){ return t?t->owner:0; }
void ax_fd_exit(ax_fdtable *t){
    if(!t) return;
    for(int i=0;i<AX_FD_MAX;i++){ ax_file *f=t->slot[i]; if(f){ t->slot[i]=NULL; t->cloexec[i]=0; close_slot_(t,f); } }
    if(hooks_.exit) hooks_.exit(hooks_.ctx,t->owner);
}
ax_file *ax_fd_get(ax_fdtable *t,int fd){ return (t&&fd>=0&&fd<AX_FD_MAX)?t->slot[fd]:NULL; }
void ax_fdtable_free(ax_fdtable *t){
    if(!t) return;
    for(int i=0;i<AX_FD_MAX;i++){ ax_file *f=t->slot[i]; t->slot[i]=NULL; close_slot_(t,f); }
    ax_free(t);
}
ax_fdtable *ax_fdtable_clone(const ax_fdtable *t){
    ax_fdtable *n=ax_fdtable_new(); if(!n||!t) return n;
    for(int i=0;i<AX_FD_MAX;i++){ n->slot[i]=t->slot[i]; if(n->slot[i]) n->slot[i]->refcount++; n->cloexec[i]=t->cloexec[i]; }
    return n;
}
static int lowest_(ax_fdtable *t){ for(int i=0;i<AX_FD_MAX;i++) if(!t->slot[i]) return i; return -AX_EMFILE; }

int ax_fd_install_file(ax_fdtable *t,ax_file *f,int cloexec){
    int n; if(!t||!f) return -AX_EINVAL;
    if((n=lowest_(t))<0) return n;
    f->refcount++; t->slot[n]=f; t->cloexec[n]=cloexec?1:0; return n;
}

int ax_fd_open(ax_fdtable *t,ax_dentry *d,uint32_t flags){
    ax_file *f; ax_dentry *od; int fd,r; uint32_t acc=flags&AX_VFS_O_ACCMODE;
    if(!t||!d||!d->inode) return -AX_ENOENT;
    if(acc==3) return -AX_EINVAL;
    if((flags&AX_O_DIRECTORY)&&!AX_S_ISDIR(d->inode->mode)) return -AX_ENOTDIR;
    if(AX_S_ISDIR(d->inode->mode)&&acc!=AX_O_RDONLY) return -AX_EISDIR;
    if(acc!=AX_O_RDONLY && ax_sb_rdonly_(d->inode->sb)) return -AX_EROFS;
    if((fd=lowest_(t))<0) return fd;
    od=ax_dentry_get(d);
    if(d->inode->sb->ops->open){                  /* per-open hook; may substitute the inode */
        ax_inode *rep=NULL;
        if((r=d->inode->sb->ops->open(d->inode,flags,&rep))){ ax_inode_put(rep); ax_dentry_put(od); return r; }
        if(rep){
            ax_dentry_put(od);
            od=ax_dentry_new(NULL,"",rep);        /* anonymous dentry owns the reference */
            if(!od){ ax_inode_put(rep); return -AX_ENOMEM; }
            od->mount=d->mount; od->flags|=AX_DENTRY_ANON; rep->sb->anon_dentries++;
        }
    }
    if((flags&AX_O_TRUNC)&&acc!=AX_O_RDONLY&&AX_S_ISREG(od->inode->mode)){
        if((r=ax_vfs_truncate(od->inode,0))){ ax_dentry_put(od); return r; } }
    f=ax_alloc(sizeof *f); if(!f){ ax_dentry_put(od); return -AX_ENOMEM; }
    f->dentry=od; f->flags=flags&~(AX_O_TRUNC|AX_O_CREAT|AX_O_EXCL|AX_O_CLOEXEC); f->refcount=1;
    t->slot[fd]=f; t->cloexec[fd]=(flags&AX_O_CLOEXEC)?1:0; return fd;
}
int ax_fd_close(ax_fdtable *t,int fd){
    ax_file *f=ax_fd_get(t,fd); if(!f) return -AX_EBADF;
    t->slot[fd]=NULL; t->cloexec[fd]=0; close_slot_(t,f); return 0;
}
int ax_fd_dup(ax_fdtable *t,int fd){
    ax_file *f=ax_fd_get(t,fd); int n; if(!f) return -AX_EBADF;
    if((n=lowest_(t))<0) return n;
    f->refcount++; t->slot[n]=f; t->cloexec[n]=0; return n;
}
int ax_fd_dup2(ax_fdtable *t,int fd,int nfd){
    ax_file *f=ax_fd_get(t,fd); if(!f) return -AX_EBADF;
    if(nfd<0||nfd>=AX_FD_MAX) return -AX_EBADF;
    if(nfd==fd) return nfd;
    f->refcount++;                       /* take the new reference before dropping the old */
    { ax_file *old=t->slot[nfd]; t->slot[nfd]=f; t->cloexec[nfd]=0; close_slot_(t,old); }
    return nfd;
}
int64_t ax_fd_read(ax_fdtable *t,int fd,void *b,size_t n){
    ax_file *f=ax_fd_get(t,fd); int64_t r; if(!f) return -AX_EBADF;
    if((f->flags&AX_VFS_O_ACCMODE)==AX_O_WRONLY) return -AX_EBADF;
    if(f->dentry->inode->sb->ops->fread && !AX_S_ISDIR(f->dentry->inode->mode))
        return f->dentry->inode->sb->ops->fread(f->dentry->inode,f,b,n);   /* the op advances the offset */
    r=ax_vfs_read(f->dentry->inode,f->offset,b,n);
    if(r>0) f->offset+=(uint64_t)r;
    return r;
}
int64_t ax_fd_write(ax_fdtable *t,int fd,const void *b,size_t n){
    ax_file *f=ax_fd_get(t,fd); int64_t r; if(!f) return -AX_EBADF;
    if((f->flags&AX_VFS_O_ACCMODE)==AX_O_RDONLY) return -AX_EBADF;
    if(f->dentry->inode->sb->ops->fwrite && !AX_S_ISDIR(f->dentry->inode->mode)){
        if(ax_sb_rdonly_(f->dentry->inode->sb)) return -AX_EROFS;
        return f->dentry->inode->sb->ops->fwrite(f->dentry->inode,f,b,n);
    }
    if(f->flags&AX_O_APPEND) f->offset=f->dentry->inode->size;
    r=ax_vfs_write(f->dentry->inode,f->offset,b,n);
    if(r>0) f->offset+=(uint64_t)r;
    return r;
}
ax_file *ax_fd_get_ref(ax_fdtable *t,int fd){ return ax_file_get(ax_fd_get(t,fd)); }
int64_t ax_fd_seek(ax_fdtable *t,int fd,int64_t off,int wh){
    ax_file *f=ax_fd_get(t,fd); int64_t base,np; if(!f) return -AX_EBADF;
    { uint32_t ty=f->dentry->inode->mode & AX_S_IFMT; if(ty==AX_S_IFIFO||ty==AX_S_IFSOCK) return -AX_ESPIPE; }
    if(AX_S_ISDIR(f->dentry->inode->mode)){      /* rewinddir only */
        if(wh==AX_SEEK_SET && off==0){ f->offset=0; return 0; }
        return -AX_EINVAL;
    }
    if(wh==AX_SEEK_SET) base=0; else if(wh==AX_SEEK_CUR) base=(int64_t)f->offset;
    else if(wh==AX_SEEK_END) base=(int64_t)f->dentry->inode->size; else return -AX_EINVAL;
    if((off>0&&base>INT64_MAX-off)) return -AX_EOVERFLOW;
    np=base+off; if(np<0) return -AX_EINVAL;
    f->offset=(uint64_t)np; return np;
}
int ax_fd_getdents(ax_fdtable *t,int fd,ax_dirent *o){
    ax_file *f=ax_fd_get(t,fd); if(!f) return -AX_EBADF;
    return ax_vfs_readdir(f->dentry->inode,&f->offset,o);
}
int ax_fd_fstat(ax_fdtable *t,int fd,ax_vfs_stat_t *o){
    ax_file *f=ax_fd_get(t,fd); if(!f) return -AX_EBADF;
    return ax_vfs_stat(f->dentry->inode,o);
}

int64_t ax_fd_pread(ax_fdtable *t,int fd,void *b,size_t n,uint64_t off){
    ax_file *f=ax_fd_get(t,fd); if(!f) return -AX_EBADF;
    if((f->flags&AX_VFS_O_ACCMODE)==AX_O_WRONLY) return -AX_EBADF;
    return ax_vfs_read(f->dentry->inode,off,b,n);
}
int64_t ax_fd_pwrite(ax_fdtable *t,int fd,const void *b,size_t n,uint64_t off){
    ax_file *f=ax_fd_get(t,fd); if(!f) return -AX_EBADF;
    if((f->flags&AX_VFS_O_ACCMODE)==AX_O_RDONLY) return -AX_EBADF;
    return ax_vfs_write(f->dentry->inode,off,b,n);
}
int ax_fd_set_cloexec(ax_fdtable *t,int fd,int on){
    if(!ax_fd_get(t,fd)) return -AX_EBADF;
    t->cloexec[fd]=on?1:0;
    return 0;
}
int ax_fd_get_cloexec(const ax_fdtable *t,int fd){
    if(!t||fd<0||fd>=AX_FD_MAX||!t->slot[fd]) return -AX_EBADF;
    return t->cloexec[fd];
}
void ax_fd_close_on_exec(ax_fdtable *t){
    for(int i=0;i<AX_FD_MAX;i++) if(t->slot[i]&&t->cloexec[i]) ax_fd_close(t,i);
}
int ax_fd_open_in(ax_fdtable *t,ax_dentry *dir,const char *name,uint32_t flags,uint32_t mode){
    ax_dentry *d=NULL; int r,fd;
    r=ax_dentry_lookup(dir,name,&d);
    if(r==0){
        if((flags&AX_O_CREAT)&&(flags&AX_O_EXCL)){ ax_dentry_put(d); return -AX_EEXIST; }
    } else if(r==-AX_ENOENT && (flags&AX_O_CREAT)){
        if((r=ax_vfs_create(dir,name,mode,&d))) return r;
    } else return r;
    fd=ax_fd_open(t,d,flags);
    ax_dentry_put(d);
    return fd;
}

int ax_fd_get_flags(const ax_fdtable *t,int fd){
    if(!t||fd<0||fd>=AX_FD_MAX||!t->slot[fd]) return -AX_EBADF;
    return (int)t->slot[fd]->flags;
}
int ax_fd_set_flags(ax_fdtable *t,int fd,uint32_t flags){
    ax_file *f=ax_fd_get(t,fd); uint32_t mut=AX_O_APPEND|AX_O_NONBLOCK, nf; int r;
    if(!f) return -AX_EBADF;
    nf=(f->flags&~mut)|(flags&mut);
    if(f->dentry->inode->sb->ops->setflags){
        if((r=f->dentry->inode->sb->ops->setflags(f->dentry->inode,nf))) return r;
    }
    f->flags=nf;
    return 0;
}

int ax_fd_ioctl(ax_fdtable *t,int fd,unsigned long cmd,void *karg){
    return ax_vfs_ioctl(ax_fd_get(t,fd),cmd,karg);
}
