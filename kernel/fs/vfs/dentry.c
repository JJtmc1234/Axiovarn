/* SPDX-License-Identifier: GPL-3.0-only */
#include "vfs_internal.h"
/* The hash folds ASCII case so one hash serves case sensitive and NOCASE superblocks;
 * equality is decided separately (exact, or folded when the superblock is NOCASE). */
static uint32_t hash_(const char *s){
    uint32_t h=2166136261u;
    while(*s){ unsigned char c=(unsigned char)*s++; if(c>='A'&&c<='Z') c=(unsigned char)(c+32); h^=c; h*=16777619u; }
    return h;
}
static int name_eq_(const ax_dentry *parent,const char *a,const char *b){
    if(parent->inode && (parent->inode->sb->flags & AX_SB_NOCASE)) return ax_streq_nocase_(a,b);
    return ax_streq_(a,b);
}

ax_dentry *ax_dentry_new(ax_dentry *parent, const char *name, ax_inode *ino){
    ax_dentry *d; size_t n;
    if(ax_name_ok_(name)) { if(!(name && !*name && !parent)) return NULL; } /* root may be "" */
    d=ax_alloc(sizeof *d); if(!d) return NULL;
    n=ax_strlen_(name); ax_memcpy_(d->name,name,n+1);
    d->hash=hash_(name); d->refcount=1;
    d->inode=ino;            /* takes over the caller's reference */
    d->parent=parent?ax_dentry_get(parent):NULL;
    if(parent){ d->mount=parent->mount; d->next_sibling=parent->children; parent->children=d; }
    return d;
}
ax_dentry *ax_dentry_get(ax_dentry *d){ if(d) d->refcount++; return d; }

static void unlink_child_(ax_dentry *d){
    ax_dentry **pp;
    if(!d->parent) return;
    for(pp=&d->parent->children; *pp; pp=&(*pp)->next_sibling)
        if(*pp==d){ *pp=d->next_sibling; break; }
}
/* The parent's child list holds no reference of its own: a child with refcount 0 is
 * freed immediately, so the list only ever contains live dentries. Cache entries stay
 * alive because the cache itself owns one reference (taken in lookup, see below). */
void ax_dentry_put(ax_dentry *d){
    ax_dentry *p;
    if(!d) return;
    if(d->refcount==0) ax_panic("ax_dentry_put: refcount underflow (%s)", d->name);
    if(--d->refcount){
        /* A cache entry below a detached dentry is unreachable by lookup: the last outside holder
         * letting go must free it, or it (and the detached parent) would pin the mount forever. */
        if(d->refcount==1 && (d->flags&AX_DENTRY_CACHED) && d->parent && (d->parent->flags&AX_DENTRY_UNHASHED)){
            d->flags&=~AX_DENTRY_CACHED; ax_dentry_put(d);
        }
        return;
    }
    p=d->parent;
    if(d->children) ax_panic("ax_dentry_put: freeing dentry '%s' with children", d->name);
    unlink_child_(d);
    if((d->flags&AX_DENTRY_ANON) && d->inode) d->inode->sb->anon_dentries--;
    ax_inode_put(d->inode);
    ax_free(d);
    ax_dentry_put(p);            /* drop the reference the child held on its parent */
}
/* Drop cached dentries nobody else references, children first. Returns nothing: whatever
 * is still referenced (open files, cwd, mounts on top) stays and makes umount fail. */
void ax_dentry_prune_(ax_dentry *d){
    ax_dentry *c=d->children, *next;
    while(c){
        next=c->next_sibling;
        ax_dentry_prune_(c);
        if((c->flags & AX_DENTRY_CACHED) && c->refcount==1 && !c->children){
            c->flags&=~AX_DENTRY_CACHED; ax_dentry_put(c);
            /* put unlinked c from the list; restart because list changed */
            c=d->children; continue;
        }
        c=next;
    }
}
ax_dentry *ax_dentry_find(ax_dentry *parent, const char *name){
    uint32_t h; ax_dentry *c;
    if(!parent||!name) return NULL;
    h=hash_(name);
    for(c=parent->children;c;c=c->next_sibling)
        if(c->hash==h && name_eq_(parent,c->name,name)) return ax_dentry_get(c);
    return NULL;
}
int ax_dentry_lookup(ax_dentry *parent, const char *name, ax_dentry **out){
    ax_dentry *d; ax_inode *ino=NULL; int r, retried=0;
    *out=NULL;
    if(!parent||!parent->inode) return -AX_ENOENT;
    if(!AX_S_ISDIR(parent->inode->mode)) return -AX_ENOTDIR;
    if(name[0]=='.' && !name[1]){ *out=ax_dentry_get(parent); return 0; }
    if(name[0]=='.' && name[1]=='.' && !name[2]){
        ax_dentry *up=parent;           /* at a mount root, climb to the mounted-on directory */
        while(!up->parent && up->mount && up->mount->mountpoint) up=up->mount->mountpoint;
        *out=ax_dentry_get(up->parent?up->parent:up);   /* the absolute root is its own parent */
        return 0;
    }
    if((r=ax_name_ok_(name))) return r;
again:
    if((d=ax_dentry_find(parent,name))){
        if(!d->inode){ ax_dentry_put(d); return -AX_ENOENT; }
        if(!retried && parent->inode->sb->ops->revalidate && parent->inode->sb->ops->revalidate(d->inode)){
            ax_dentry_put(d);                      /* stale: forget it and ask the filesystem once more */
            ax_dentry_invalidate(parent,name);
            retried=1; goto again;
        }
        *out=d; return 0;
    }
    if(!parent->inode->sb->ops->lookup) return -AX_ENOSYS;
    r=parent->inode->sb->ops->lookup(parent->inode,name,&ino);
    if(r==-AX_ENOENT){
        if(!(parent->inode->sb->type->flags & AX_FS_NONEGCACHE)){
            d=ax_dentry_new(parent,name,NULL);   /* negative entry, owned by the cache alone */
            if(d) d->flags|=AX_DENTRY_CACHED;
        }
        return -AX_ENOENT;
    }
    if(r) return r;
    d=ax_dentry_new(parent,name,ino);
    if(!d){ ax_inode_put(ino); return -AX_ENOMEM; }
    d->flags|=AX_DENTRY_CACHED;  /* the creation reference now belongs to the cache */
    ax_dentry_get(d);            /* the caller's reference */
    *out=d; return 0;
}
static void mark_detached_(ax_dentry *d){
    ax_dentry *c;
    d->flags|=AX_DENTRY_UNHASHED;
    for(c=d->children;c;c=c->next_sibling) mark_detached_(c);
}
void ax_dentry_invalidate(ax_dentry *parent, const char *name){
    ax_dentry *d=ax_dentry_find(parent,name);
    if(!d) return;
    ax_dentry_prune_(d);         /* free cache-only children so the subtree cannot be orphaned */
    unlink_child_(d);            /* no later find() may return it */
    mark_detached_(d);           /* the held remainder of the subtree is detached with it */
    if(d->flags & AX_DENTRY_CACHED){ d->flags&=~AX_DENTRY_CACHED; ax_dentry_put(d); }
    ax_dentry_put(d);            /* the find reference; frees it unless still in use */
}
