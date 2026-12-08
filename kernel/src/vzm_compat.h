/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _LINUX_VZM_COMPAT_H
#define _LINUX_VZM_COMPAT_H

#include <linux/version.h>
#include <linux/fs.h>
#include <linux/dcache.h>
#include <linux/namei.h>
#include <linux/rcupdate.h>

#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 10, 0)
#error "VoidZMount requires Linux 5.10 or newer"
#endif

/*
 * Kernel API compatibility layer for VoidZMount.
 *
 * Everything that depends on a kernel version lives here or in a clearly
 * marked #if block at the single place where the API changed. The rest of the
 * VFS implementation must stay version-agnostic.
 */

/* mount idmap / user namespace argument: added in 5.12, renamed in 6.3 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 3, 0)
    #define IDMAP_PATH(path) mnt_idmap((path).mnt),
    #define IDMAP_ARG struct mnt_idmap *idmap,
    #define IDMAP_CALL idmap,
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(5, 12, 0)
    #define IDMAP_PATH(path) mnt_user_ns((path).mnt),
    #define IDMAP_ARG struct user_namespace *mnt_userns,
    #define IDMAP_CALL mnt_userns,
#else
    #define IDMAP_PATH(path)
    #define IDMAP_ARG
    #define IDMAP_CALL
#endif

/*
 * Android common kernel 5.10 still passes @flags to xattr_handler->get and
 * __vfs_getxattr(); upstream 5.10 and all 5.15+ kernels do not. The Makefile
 * sets VZM_XATTR_GET_HAS_FLAGS by probing the actual header.
 */
#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 15, 0) && defined(VZM_XATTR_GET_HAS_FLAGS)
    #define VZM_XATTR_GET_FLAGS 1
#else
    #define VZM_XATTR_GET_FLAGS 0
#endif

#if VZM_XATTR_GET_FLAGS
    #define VZM_XATTR_GET_DECL , int flags
    #define VZM_XATTR_GET_FWD  , flags
#else
    #define VZM_XATTR_GET_DECL
    #define VZM_XATTR_GET_FWD
#endif

/* dir_context actor return type changed from int to bool in 6.1 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 1, 0)
    #define VZM_ACTOR_RET bool
    #define VZM_ACTOR_CONTINUE true
#else
    #define VZM_ACTOR_RET int
    #define VZM_ACTOR_CONTINUE 0
#endif

/* inode state is read through an accessor from 6.19 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 19, 0)
    #define vzm_inode_is_new(inode) (inode_state_read_once(inode) & I_NEW)
#else
    #define vzm_inode_is_new(inode) (inode->i_state & I_NEW)
#endif

#if LINUX_VERSION_CODE < KERNEL_VERSION(4, 13, 0)
#define sb_rdonly(sb) ((sb)->s_flags & MS_RDONLY)
#endif

/* lookup_one_len_unlocked gained an idmap argument in 6.16 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 16, 0)
# define vzm_lookup_one_len_unlocked(name, dentry, len) \
    lookup_one_unlocked(&nop_mnt_idmap, &(struct qstr)QSTR_INIT((name), (len)), dentry)
#else
# define vzm_lookup_one_len_unlocked lookup_one_len_unlocked
#endif

#ifndef for_each_alias
#define for_each_alias(dentry, inode) \
    hlist_for_each_entry(dentry, &(inode)->i_dentry, d_u.d_alias)
#endif

#ifndef DCACHE_DONTCACHE
# define DCACHE_DONTCACHE 0
#endif

/* struct inode time fields were flattened in 6.12; ctime accessors added in 6.6 */
static inline void vzm_sync_inode_times(struct inode *v_inode, struct inode *r_inode)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 12, 0)
    v_inode->i_atime_sec = r_inode->i_atime_sec;
    v_inode->i_atime_nsec = r_inode->i_atime_nsec;
    v_inode->i_mtime_sec = r_inode->i_mtime_sec;
    v_inode->i_mtime_nsec = r_inode->i_mtime_nsec;
    v_inode->i_ctime_sec = r_inode->i_ctime_sec;
    v_inode->i_ctime_nsec = r_inode->i_ctime_nsec;
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(6, 6, 0)
    v_inode->i_atime = r_inode->i_atime;
    v_inode->i_mtime = r_inode->i_mtime;
    inode_set_ctime_to_ts(v_inode, inode_get_ctime(r_inode));
#else
    v_inode->i_atime = r_inode->i_atime;
    v_inode->i_mtime = r_inode->i_mtime;
    v_inode->i_ctime = r_inode->i_ctime;
#endif
}

/* file_operations->iterate was removed in 6.6 */
static inline int vzm_call_iterate(struct file *file, struct dir_context *ctx,
                                   const struct file_operations *fop)
{
    if (!fop)
        return -ENOTDIR;
    if (fop->iterate_shared)
        return fop->iterate_shared(file, ctx);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 6, 0)
    else if (fop->iterate)
        return fop->iterate(file, ctx);
#endif
    return -ENOTDIR;
}

/* dentry_operations->d_revalidate signature changed in 6.14 */
static inline int vzm_call_orig_revalidate(const struct dentry_operations *dops,
                                           struct inode *parent_inode,
                                           const struct qstr *name,
                                           struct dentry *dentry, unsigned int flags)
{
    if (!dops || !dops->d_revalidate)
        return 1;
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 14, 0)
    return dops->d_revalidate(parent_inode, name, dentry, flags);
#else
    return dops->d_revalidate(dentry, flags);
#endif
}

static __always_inline void __vzm_rcu_unlock(int *g)
{
    (void)g;
    rcu_read_unlock();
}
#define rcu_guard() rcu_read_lock(); int __attribute__((cleanup(__vzm_rcu_unlock), unused)) __UNIQUE_ID(rcug)

#endif /* _LINUX_VZM_COMPAT_H */
