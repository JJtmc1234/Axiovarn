/* SPDX-License-Identifier: GPL-3.0-only */
#include "vfs_internal.h"
ax_inode *ax_inode_new(ax_super *sb, uint64_t ino, uint32_t mode){
    ax_inode *i; if(!sb) return NULL;
    i=ax_alloc(sizeof *i); if(!i) return NULL;
    i->sb=sb; i->ino=ino; i->mode=mode; i->nlink=1; i->refcount=1;
    sb->open_inodes++;
    return i;
}
ax_inode *ax_inode_get(ax_inode *i){ if(i) i->refcount++; return i; }
void ax_inode_put(ax_inode *i){
    if(!i) return;
    if(i->refcount==0) ax_panic("ax_inode_put: refcount underflow (ino %lu)", (unsigned long)i->ino);
    if(--i->refcount) return;
    if(i->sb->ops && i->sb->ops->release) i->sb->ops->release(i);
    i->sb->open_inodes--;
    ax_free(i);
}
