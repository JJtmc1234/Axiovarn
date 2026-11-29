/* SPDX-License-Identifier: MIT */
/* VFS core + tmpfs (W04) + FAT32 (W05) on a file-backed block device (W03).
 * Needs a merged tree (all of kernel/fs/{vfs,tmpfs,fat32,blockdev}). Host test, not a kernel test.
 * usage: test_integration <fat32-image-file> <writable-copy-of-it>   (see run_integration.sh; image holds hello.txt "hello world\n" and subdir/nested.txt) */
#include <axfs/vfs.h>
#include <axfs/blockdev.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static long live; static int warns;
void *ax_alloc(size_t n){ void *p=calloc(1,n); if(p) live++; return p; }
void  ax_free(void *p){ if(p){ live--; free(p);} }
void  ax_log(int l,const char *f,...){ (void)f; if(l<=AX_LOG_WARN) warns++; }
void  ax_panic(const char *f,...){ va_list a; va_start(a,f); fprintf(stderr,"PANIC: "); vfprintf(stderr,f,a); va_end(a); fputc('\n',stderr); exit(1); }
uint64_t ax_time_now(void){ return 1700000000u; }
int tmpfs_register(void); int ax_fat32_init(void);

static int fails, checks;
#define CHECK(c) do{ checks++; if(!(c)){ fails++; printf("FAIL line %d: %s\n",__LINE__,#c);} }while(0)

int main(int argc,char **argv){
    if(argc<3) return 2;
    ax_blockdev *bd=ax_filedev_open(argv[1],512,1);       /* read only, regular files only */
    CHECK(bd!=NULL); if(!bd) return 1;
    CHECK(tmpfs_register()==0 && ax_fat32_init()==0);
    ax_mount *tm,*fm; ax_dentry *root,*mnt,*fr,*d,*d2; char buf[64]; ax_vfs_stat_t st; ax_dirent de;

    CHECK(ax_vfs_mount("tmpfs",NULL,"size=1m",NULL,&tm)==0);
    CHECK(ax_vfs_mount("fat32",bd,NULL,NULL,&fm)==-AX_EBUSY);     /* a root already exists */
    root=ax_vfs_root();
    CHECK(ax_vfs_mkdir(root,"mnt",0755,&mnt)==0);
    CHECK(ax_vfs_mount("fat32",NULL,NULL,mnt,&fm)==-AX_EINVAL);   /* block fs needs a device */
    { int mr=ax_vfs_mount("fat32",bd,NULL,mnt,&fm); if(mr) printf("fat32 mount returned %d\n",mr); CHECK(mr==0); }
    if(!fm){ printf("mount fat32 failed, aborting\n"); return 1; }
    CHECK(fm->sb->flags & AX_SB_RDONLY);
    fr=ax_vfs_mounted_root(mnt); CHECK(fr==fm->root);

    /* read through the FAT32 mount */
    CHECK(ax_dentry_lookup(fr,"hello.txt",&d)==0 && d->inode->size==12 && ax_vfs_mount_of(d)==fm);
    ax_fdtable *t=ax_fdtable_new(); int fd=ax_fd_open(t,d,AX_O_RDONLY); CHECK(fd==0);
    CHECK(ax_fd_read(t,fd,buf,sizeof buf)==12 && !memcmp(buf,"hello world\n",12));
    CHECK(ax_fd_write(t,fd,"x",1)==-AX_EBADF);
    CHECK(ax_fd_open(t,d,AX_O_RDWR)==-AX_EROFS);
    CHECK(ax_fd_fstat(t,fd,&st)==0 && st.size==12 && st.dev==fm->sb->dev && st.dev!=tm->sb->dev);
    /* "." and ".." where FAT32 has none for its root: ".." of the mount root = parent of /mnt = "/" */
    CHECK(ax_dentry_lookup(fr,"..",&d2)==0 && d2==root); ax_dentry_put(d2);
    CHECK(ax_dentry_lookup(fr,".",&d2)==0 && d2==fr); ax_dentry_put(d2);
    CHECK(ax_dentry_lookup(fr,"subdir",&d2)==0 && AX_S_ISDIR(d2->inode->mode));
    { ax_dentry *n; CHECK(ax_dentry_lookup(d2,"nested.txt",&n)==0 && n->inode->size==7); ax_dentry_put(n);
      CHECK(ax_dentry_lookup(d2,"..",&n)==0 && n==fr); ax_dentry_put(n); }
    ax_dentry_put(d2);
    int dfd=ax_fd_open(t,fr,AX_O_RDONLY),cnt=0; while(ax_fd_getdents(t,dfd,&de)==1) cnt++;
    CHECK(cnt>=7);
    /* write-type ops on the read-only fat32 mount */
    CHECK(ax_vfs_create(fr,"new",0644,&d2)==-AX_EROFS);
    CHECK(ax_vfs_unlink(fr,"hello.txt")==-AX_EROFS);
    CHECK(ax_vfs_link(fr,"h2",d->inode,&d2)==-AX_EROFS);
    { ax_setattr sa={ .valid=AX_ATTR_MODE, .mode=0600 }; CHECK(ax_vfs_setattr(d->inode,&sa)==-AX_EROFS); }
    /* cross-filesystem link/rename */
    { ax_dentry *tf; CHECK(ax_vfs_create(root,"t.txt",0644,&tf)==0);
      CHECK(ax_vfs_link(root,"t2",d->inode,&d2)==-AX_EXDEV);        /* fat32 inode into tmpfs dir */
      CHECK(ax_vfs_rename(root,"t.txt",fr,"t.txt")==-AX_EXDEV);
      ax_dentry_put(tf); }
    /* busy handling and clean teardown */
    CHECK(ax_vfs_umount(fm)==-AX_EBUSY);                          /* open fds hold dentries */
    CHECK(ax_vfs_umount(tm)==-AX_EBUSY);                          /* fat32 mounted on top */
    ax_fdtable_free(t); ax_dentry_put(d); ax_dentry_put(fr);
    CHECK(ax_vfs_umount(fm)==0);

    /* FAT32 read-write through the VFS on a writable copy, then remount to prove it reached the device */
    { ax_blockdev *wd=ax_filedev_open(argv[2],512,0); ax_mount *wm; ax_fdtable *u=ax_fdtable_new();
      ax_dentry *wr,*dd,*f2; unsigned char pat[5000],rb[5000]; int g,r;
      CHECK(wd!=NULL); if(!wd) return 1;
      for(unsigned i=0;i<sizeof pat;i++) pat[i]=(unsigned char)(i*7+3);
      CHECK(ax_vfs_mount("fat32",wd,NULL,mnt,&wm)==0 && !(wm->sb->flags&AX_SB_RDONLY));
      wr=ax_vfs_mounted_root(mnt);
      g=ax_fd_open_in(u,wr,"new.txt",AX_O_RDWR|AX_O_CREAT|AX_O_EXCL,0644); CHECK(g>=0);
      CHECK(ax_fd_open_in(u,wr,"new.txt",AX_O_RDWR|AX_O_CREAT|AX_O_EXCL,0644)==-AX_EEXIST);
      CHECK(ax_fd_write(u,g,pat,sizeof pat)==(int64_t)sizeof pat);                    /* ~10 clusters of 512 B */
      CHECK(ax_fd_pread(u,g,rb,sizeof rb,0)==(int64_t)sizeof rb && !memcmp(rb,pat,sizeof pat));
      CHECK(ax_vfs_mkdir(wr,"newdir",0755,&dd)==0 && ax_vfs_create(dd,"inner.txt",0644,&f2)==0);
      ax_dentry_put(f2);
      CHECK(ax_vfs_truncate(ax_fd_get(u,g)->dentry->inode,1000)==0 && ax_fd_get(u,g)->dentry->inode->size==1000);
      CHECK(ax_vfs_create(wr,"gone.txt",0644,&f2)==0); ax_dentry_put(f2);
      CHECK(ax_vfs_unlink(wr,"gone.txt")==0 && ax_dentry_lookup(wr,"gone.txt",&f2)==-AX_ENOENT);
      CHECK(ax_vfs_rmdir(wr,"newdir")==-AX_ENOTEMPTY);
      CHECK(ax_vfs_unlink(dd,"inner.txt")==0 && ax_vfs_rmdir(wr,"newdir")==0);
      ax_dentry_put(dd);
      CHECK(ax_vfs_link(wr,"lnk",ax_fd_get(u,g)->dentry->inode,&f2)==-AX_EPERM);      /* FAT has no hard links */
      { ax_setattr sa={ .valid=AX_ATTR_MTIME, .mtime=1700000000u }; r=ax_vfs_setattr(ax_fd_get(u,g)->dentry->inode,&sa); CHECK(r==0); }
      CHECK(ax_fd_close(u,g)==0);
      ax_dentry_put(wr);
      CHECK(ax_vfs_umount(wm)==0);                                                    /* syncs */
      ax_bd_close(wd);
      /* remount from the file and check persistence */
      wd=ax_filedev_open(argv[2],512,1);
      CHECK(ax_vfs_mount("fat32",wd,NULL,mnt,&wm)==0);
      wr=ax_vfs_mounted_root(mnt);
      CHECK(ax_dentry_lookup(wr,"new.txt",&f2)==0 && f2->inode->size==1000);
      g=ax_fd_open(u,f2,AX_O_RDONLY); CHECK(g>=0 && ax_fd_read(u,g,rb,sizeof rb)==1000 && !memcmp(rb,pat,1000));
      CHECK(f2->inode->mtime>=1699999990u && f2->inode->mtime<=1700000010u);          /* FAT mtime has 2 s granularity */
      ax_fd_close(u,g); ax_dentry_put(f2);
      CHECK(ax_dentry_lookup(wr,"gone.txt",&f2)==-AX_ENOENT && ax_dentry_lookup(wr,"newdir",&f2)==-AX_ENOENT);
      CHECK(ax_dentry_lookup(wr,"hello.txt",&f2)==0 && f2->inode->size==12); ax_dentry_put(f2);   /* old data intact */
      ax_dentry_put(wr);
      CHECK(ax_vfs_umount(wm)==0);
      ax_bd_close(wd); ax_fdtable_free(u);
    }
    ax_dentry_put(mnt);
    ax_dentry_invalidate(root,"mnt"); ax_dentry_invalidate(root,"t.txt");
    ax_dentry_put(root);
    CHECK(ax_vfs_umount(tm)==0);
    ax_bd_close(bd);
    CHECK(live==0); CHECK(warns==0);
    printf("integration (vfs+tmpfs+fat32+filedev): %d checks, %d failed, live_allocs=%ld\n",checks,fails,live);
    return fails!=0;
}
