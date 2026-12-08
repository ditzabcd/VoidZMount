/*
 * VoidZMount kernel VFS engine.
 *
 * Derived from NoMount (https://github.com/maxsteeel/nomount),
 * Copyright (C) maxsteeel, GPL-2.0. Modifications by the VoidZMount authors.
 * See the "License and attribution" section of README.md.
 */

#ifndef _LINUX_VOIDZMOUNT_H
#define _LINUX_VOIDZMOUNT_H

#include <linux/types.h>
#include <linux/slab.h>
#include <linux/fs.h>
#include <linux/dcache.h>
#include <linux/namei.h>
#include <linux/idr.h>
#include <linux/list.h>
#include <linux/hashtable.h>
#include <linux/rcupdate.h>
#include <linux/workqueue.h>
#include <linux/rwsem.h>
#include <linux/atomic.h>
#include <linux/file.h>
#include <linux/magic.h>
#include <linux/exportfs.h>
#include <linux/highmem.h>
#include <linux/version.h>
#include <linux/compat.h>

#define VOIDZMOUNT_BASE_VERSION "23"
#ifdef VOIDZMOUNT_COMMIT_COUNT
    #define VOIDZMOUNT_VERSION VOIDZMOUNT_BASE_VERSION " (" VOIDZMOUNT_COMMIT_COUNT ")"
#else
    #define VOIDZMOUNT_VERSION VOIDZMOUNT_BASE_VERSION
#endif

#define VZM_MAGIC_SIG 0x564F49445A4D4E54ULL /* hash domain separator: "VOIDZMNT" */
#define VZM_FLAG_IS_DIR      (1 << 0)
#define VZM_FLAG_VIRTUAL_DIR (1 << 1)
#define VZM_FLAG_WHITEOUT    (1 << 2)
#define VZM_FLAG_OPAQUE      (1 << 3)

/* Cleanup flags */
#define VZM_CLEAR_UIDS  (1 << 0)
#define VZM_CLEAR_RULES (1 << 1)
#define VZM_CLEAR_EXIT  (1 << 2)

#define VZM_LEAF_HT_BITS 10
static struct vzm_uid_array __rcu *vzm_uids;
static DEFINE_HASHTABLE(vzm_leaves_ht, VZM_LEAF_HT_BITS);
static DEFINE_MUTEX(vzm_mutex);
static LIST_HEAD(vzm_sb_list);
static struct vzm_rule_array *vzm_retired_arrays;
static struct vzm_leaf *vzm_retired_leaves;

#define vzm_get_child_name(leaf) ((leaf)->paths + (leaf)->v_len - (leaf)->child_len)

struct vzm_dir_ops {
    const struct inode_operations *orig_iop;
    const struct file_operations *orig_fop;
    struct vzm_dir_node *dir_node;
    const struct dentry_operations *orig_dops;

    struct inode_operations fake_iop;
    struct file_operations fake_fop;
    struct dentry_operations fake_dops;
    struct rcu_head rcu;
};

struct vzm_sop {
    struct super_operations fake_sop; /* MUST remain at offset 0 */
    const struct super_operations *orig_sop;
    const struct xattr_handler **orig_xattr;
    const struct xattr_handler **fake_xattr;
    struct export_operations fake_export_op;
    const struct export_operations *orig_export_op;
    struct super_block *sb;
    struct rcu_head rcu;
    struct list_head list;
};

struct vzm_inode_info {
    struct path r_path;
    union {
        struct vzm_dir_node *dir_node;
        struct vzm_leaf *leaf;
        const void *node;
    };
    struct file *r_file;
    struct rcu_head rcu;
    bool opaque;
    bool backing_child;
};

struct vzm_child {
    struct vzm_leaf *leaf;
    u32 hash;
};

struct vzm_child_array {
    struct rcu_head rcu;
    int count;
    u16 bucket_slots;
    u32 starts[] __aligned(4);
};

struct vzm_dir_node {
    struct rcu_head rcu;
    struct vzm_child_array __rcu *children;
    int readdir_count;
    atomic_t refs;
    struct dentry *pinned_dentry;
    struct vzm_leaf *owner;
};

struct vzm_rule {
    struct path r_path;
    unsigned int target_uid;
    unsigned int uid_end;
    unsigned int deny_start;
    unsigned int deny_end;
    u16 flags;
};

static inline struct inode *vzm_rule_inode(const struct vzm_rule *rule)
{
    return rule->r_path.dentry ? d_backing_inode(rule->r_path.dentry) : NULL;
}

struct vzm_rule_array {
    struct vzm_rule_array *next;
    int count;
    int uid_count;
    struct vzm_rule rules[];
};

struct vzm_leaf {
    struct path anchor;
    struct vzm_rule_array __rcu *rules;
    struct vzm_dir_node *this_dir;
    struct vzm_dir_node *parent_dir;
    unsigned long v_ino;
    atomic_t refs;
    u32 v_hash;
    u16 v_len;
    u16 child_len;
    u16 child_hash;
    bool native_file;
    union {
        struct hlist_node ht_node;
        struct vzm_leaf *next;
        struct rcu_head rcu;
    };
    char paths[];
};

struct vzm_rule_info {
    u16 flags;
    bool backing_child;
    unsigned long v_ino;
    unsigned long key;
    struct path r_path;
    struct vzm_dir_node *this_dir;
    struct vzm_leaf *leaf;
};

#define VZM_UID_BLOOM_WORDS 16

struct vzm_uid_array {
    struct rcu_head rcu;
    int count;
    u64 bloom_mask[VZM_UID_BLOOM_WORDS];
    uid_t uids[];
};

static inline struct vzm_child *vzm_entries(struct vzm_child_array *arr)
{
    uintptr_t p = (uintptr_t)arr->starts + arr->bucket_slots * sizeof(u32);
    return (struct vzm_child *)((p + 7) & ~(uintptr_t)7);
}

static inline u16 vzm_child_slots_for(int count)
{
    if (count <= 2)    return 0;
    if (count <= 16)   return 9;
    if (count <= 64)   return 33;
    if (count <= 256)  return 129;
    if (count <= 1024) return 257;
    return 513;
}

static inline u32 vzm_child_bucket(struct vzm_child_array *arr, u32 hash)
{
    return (hash >> 5) & (arr->bucket_slots - 2);
}

/*** Operation Vectors ***/
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 16, 0)
static const struct file_operations vzm_file_fops_mmap_prepare;
#endif
static const struct file_operations vzm_file_fops;
static const struct inode_operations vzm_file_iops;
static const struct file_operations vzm_dir_fops;
static const struct inode_operations vzm_dir_iops;
static const struct dentry_operations vzm_dops;

/*** Forward Declarations ***/
extern int vfs_path_lookup(struct dentry *, struct vfsmount *, const char *, unsigned int, struct path *);
static struct dentry *vzm_hijacked_lookup(struct inode *dir, struct dentry *dentry, unsigned int flags);
static int vzm_hijacked_iterate_dir(struct file *file, struct dir_context *ctx);
static void vzm_hijacked_put_super(struct super_block *sb);
static void vzm_hijack_dentry_ops(struct inode *dir, struct dentry *dentry, bool injected);
static void vzm_dir_put(struct vzm_dir_node *dir_node);
static void vzm_leaf_put(struct vzm_leaf *leaf);
static int vzm_del_rule_locked(const char *path, u16 len, unsigned int uid, unsigned int uid_end, unsigned int deny_start, unsigned int deny_end);
static void vzm_clear_state(int clear_flags);

/* =====================================================================
 * VoidZMount VFS Offset Protocol
 * =====================================================================
 * 64-bit layout: [ 16-bit 'vz' ][ 16-bit FRAG ][ 32-bit ID ]
 * 32-bit layout: [ 16-bit 'vz' ][ 16-bit ID ]
 */
#define VZM_SIG_16 0x767AULL /* "vz" */

static inline bool vzm_is_virtual_pos(loff_t pos)
{
#ifdef CONFIG_COMPAT
    if (in_compat_syscall())
        return (pos & 0xFFFF0000ULL) == (VZM_SIG_16 << 16);
#endif
    return (pos & 0xFFFF000000000000ULL) == (VZM_SIG_16 << 48);
}

static inline loff_t vzm_pack_pos(u32 id, u32 frag)
{
#ifdef CONFIG_COMPAT
    if (in_compat_syscall())
        return (VZM_SIG_16 << 16) | (id & 0xFFFF);
#endif
    return ((loff_t)VZM_SIG_16 << 48) | ((loff_t)(frag & 0xFFFF) << 32) | id;
}

static inline u32 vzm_unpack_frag(loff_t pos)
{
#ifdef CONFIG_COMPAT
    if (in_compat_syscall())
        return 0;
#endif
    return (u32)((pos >> 32) & 0xFFFF);
}

static inline u32 vzm_unpack_pos(loff_t pos)
{
#ifdef CONFIG_COMPAT
    if (in_compat_syscall())
        return pos & 0xFFFF;
#endif
    return (u32)pos;
}

/* --- UIDs Array RCU Management (Sorted + Bloom Filter) --- */
static __always_inline void vzm_uid_bloom_set(struct vzm_uid_array *arr, uid_t uid)
{
    arr->bloom_mask[(uid >> 6) & (VZM_UID_BLOOM_WORDS - 1)] |= 1ULL << (uid & 63);
}

static __always_inline bool vzm_uid_bloom_test(struct vzm_uid_array *arr, uid_t uid)
{
    return !!(arr->bloom_mask[(uid >> 6) & (VZM_UID_BLOOM_WORDS - 1)] & (1ULL << (uid & 63)));
}

static inline int vzm_uid_add(uid_t target)
{
    struct vzm_uid_array *old, *new_arr;
    int count = 0, pos = 0;

    if ((old = rcu_dereference_protected(vzm_uids, lockdep_is_held(&vzm_mutex)))) {
        count = old->count;
        while (pos < count && old->uids[pos] < target)
            pos++;
        if (pos < count && old->uids[pos] == target)
            return -EEXIST;
    }

    if (!(new_arr = kmalloc(sizeof(*new_arr) + (count + 1) * sizeof(uid_t), GFP_KERNEL)))
        return -ENOMEM;

    new_arr->count = count + 1;
    if (old) {
        if (pos > 0)
            memcpy(new_arr->uids, old->uids, pos * sizeof(uid_t));
        if (pos < count)
            memcpy(new_arr->uids + pos + 1, old->uids + pos, (count - pos) * sizeof(uid_t));
        memcpy(new_arr->bloom_mask, old->bloom_mask, sizeof(new_arr->bloom_mask));
    } else {
        memset(new_arr->bloom_mask, 0, sizeof(new_arr->bloom_mask));
    }
    new_arr->uids[pos] = target;
    vzm_uid_bloom_set(new_arr, target);
    rcu_assign_pointer(vzm_uids, new_arr);
    if (old)
        kfree_rcu(old, rcu);
    return 0;
}

#include "vzm_compat.h"

static inline struct dentry *vzm_hash_and_lookup(struct dentry *dir, struct qstr *n)
{
    n->hash = full_name_hash(dir, n->name, n->len);
    return (unlikely(dir->d_flags & DCACHE_OP_HASH) && dir->d_op->d_hash(dir, n) < 0) ? NULL : d_lookup(dir, n);
}

static inline struct vzm_dir_ops *vzm_get_vzm_iop(const struct inode_operations *iop)
{
    if (likely(iop) && iop->lookup == vzm_hijacked_lookup)
        return container_of(iop, struct vzm_dir_ops, fake_iop);
    return NULL;
}

static inline struct vzm_dir_ops *vzm_get_vzm_fop(const struct file_operations *fop)
{
    if (unlikely(!fop))
        return NULL;
    if (fop->iterate_shared == vzm_hijacked_iterate_dir)
        return container_of(fop, struct vzm_dir_ops, fake_fop);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 6, 0)
    if (fop->iterate == vzm_hijacked_iterate_dir)
        return container_of(fop, struct vzm_dir_ops, fake_fop);
#endif
    return NULL;
}

static inline struct vzm_sop *vzm_get_vzm_sop(const struct super_operations *sop)
{
    if (likely(sop) && sop->put_super == vzm_hijacked_put_super)
        return container_of(sop, struct vzm_sop, fake_sop);
    return NULL;
}

#define VZM_DOP_INITIALIZING ((const struct dentry_operations *)1L)
static inline const struct dentry_operations *vzm_get_orig_dops(struct vzm_dir_ops *iop)
{
    const struct dentry_operations *dops;
    if (!iop)
        return NULL;
    dops = smp_load_acquire(&iop->orig_dops);
    return (dops == VZM_DOP_INITIALIZING) ? NULL : dops;
}

static inline bool vzm_inode_is_virtual(struct inode *inode)
{
    return inode->i_op == &vzm_file_iops || inode->i_op == &vzm_dir_iops;
}

static bool vzm_is_pseudo_fs(struct super_block *sb)
{
    switch (sb->s_magic) {
    case PROC_SUPER_MAGIC:
    case SYSFS_MAGIC:
    case DEVPTS_SUPER_MAGIC:
    case DEBUGFS_MAGIC:
    case TRACEFS_MAGIC:
    case SECURITYFS_MAGIC:
    case CGROUP_SUPER_MAGIC:
#ifdef CGROUP2_SUPER_MAGIC
    case CGROUP2_SUPER_MAGIC:
#endif
    case SELINUX_MAGIC:
    case BPF_FS_MAGIC:
        return true;
    default:
        return false;
    }
}

static bool vzm_is_kernfs(struct super_block *sb)
{
    switch (sb->s_magic) {
    case SYSFS_MAGIC:
    case CGROUP_SUPER_MAGIC:
#ifdef CGROUP2_SUPER_MAGIC
    case CGROUP2_SUPER_MAGIC:
#endif
    case TRACEFS_MAGIC:
    case SECURITYFS_MAGIC:
    case BPF_FS_MAGIC:
    case DEBUGFS_MAGIC:
        return true;
    default:
        return false;
    }
}

static bool vzm_dir_lookup_tolerates_cross_sb(struct super_block *sb)
{
    switch (sb->s_magic) {
    case F2FS_SUPER_MAGIC:
    case EXT4_SUPER_MAGIC:
#if defined(EROFS_SUPER_MAGIC_V1) && BITS_PER_LONG == 64
    case EROFS_SUPER_MAGIC_V1:
#endif
    case SQUASHFS_MAGIC:
        return true;
    default:
        return false;
    }
}

static inline int vzm_drop_dentry(struct dentry *dentry, unsigned int flags, bool weak)
{
    if (flags & LOOKUP_RCU)
        return -ECHILD;
    d_drop(dentry);
    return weak ? -ESTALE : 0;
}

#endif /* _LINUX_VOIDZMOUNT_H */