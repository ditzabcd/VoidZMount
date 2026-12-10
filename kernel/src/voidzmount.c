// SPDX-License-Identifier: GPL-2.0
/*
 * VoidZMount - mountless VFS redirection engine.
 *
 * Independent implementation against the public Linux VFS API. The engine
 * keeps an immutable rule tree per virtual name, hooks the lookup/readdir
 * vectors of the real parent directories, and materialises proxy inodes that
 * forward attributes and I/O to the configured backing path.
 */

#include "voidzmount.h"

/* Rule flags */
#define VZ_RULE_DIR      0x0001
#define VZ_RULE_WHITEOUT 0x0002
#define VZ_RULE_VIRTUAL  0x0004
#define VZ_RULE_OPAQUE   0x0008

/* Virtual directory position cookie: 0x767a in the top 16 bits. */
#define VZ_POS_MARK 0x767A000000000000ULL
/* 32-bit processes only see 32-bit directory offsets (16-bit index). */
#define VZ_POS_MARK32 0x767A0000ULL

struct vz_node;
struct vz_anchor;
struct vz_rule;

struct vz_rule {
	struct list_head link;
	struct vz_node *node;
	struct path target;
	struct inode *target_inode;
	u32 uid_lo;
	u32 uid_hi;
	u32 deny_lo;
	u32 deny_hi;
	char *src;
	u16 flags;
	bool dead;
};

struct vz_node {
	struct list_head all;		/* every node, for teardown */
	struct list_head sibling;	/* in parent node or anchor */
	struct list_head children;
	struct list_head rules;		/* restricted selectors, ascending */
	struct vz_rule *global;		/* selector 0-0, applied last */
	struct vz_anchor *anchor;
	struct vz_node *parent;
	u32 hash;
	u32 v_ino;
	u16 name_off;
	u16 name_len;
	char *path;
};

struct vz_inode {
	struct path target;
	struct inode *target_inode;
	struct vz_node *node;
	struct vz_rule *rule;
	struct rcu_head rcu;
	unsigned long v_ino;
	bool backing_child;
	bool opaque;
};

struct vz_anchor {
	struct list_head link;
	struct list_head children;
	struct path path;
	struct rcu_head rcu;
	struct inode *inode;
	struct inode_operations iops;
	struct file_operations fops;
	const struct inode_operations *real_iops;
	const struct file_operations *real_fops;
	bool installed;
};

struct vz_xattr {
	struct xattr_handler fake;
	const struct xattr_handler *orig;
};

struct vz_sb {
	struct list_head link;
	struct super_block *sb;
	const struct super_operations *real_sop;
	struct super_operations sop;
	const void *real_xattr;
	const struct xattr_handler **fake_xattr;
	struct vz_xattr *xattr;
	int xattr_count;
	const struct export_operations *real_export;
	struct export_operations export;
	bool kernfs;
	bool sop_hooked;
	bool export_hooked;
	bool xattr_hooked;
};

static LIST_HEAD(vz_nodes);
static LIST_HEAD(vz_anchors);
static LIST_HEAD(vz_sbs);
static bool vz_block_isolated;
static u32 *vz_bypass;
static int vz_bypass_count;
static char *vz_config_path = "/data/adb/voidzmount/config/rules.conf";

static const struct inode_operations vz_file_iops;
static const struct file_operations vz_file_fops;
static const struct inode_operations vz_dir_iops;
static const struct file_operations vz_dir_fops;
static const struct dentry_operations vz_dops;
static struct dentry *vz_anchor_lookup(struct inode *dir, struct dentry *dentry, unsigned int flags);
static int vz_anchor_iterate(struct file *file, struct dir_context *ctx);
static int vz_drop_inode(struct inode *inode);
static void vz_evict_inode(struct inode *inode);
static void vz_put_super(struct super_block *sb);
static int vz_encode_fh(struct inode *inode, __u32 *fh, int *max_len, struct inode *parent);
static int vz_xattr_set(const struct xattr_handler *handler, IDMAP_ARG
			struct dentry *dentry, struct inode *inode, const char *name,
			const void *value, size_t size, int flags);
static int vz_anchor_unlink(struct inode *dir, struct dentry *dentry);
static int vz_anchor_rmdir(struct inode *dir, struct dentry *dentry);
static int vz_anchor_rename(IDMAP_ARG struct inode *old_dir, struct dentry *old_dentry,
			    struct inode *new_dir, struct dentry *new_dentry,
			    unsigned int flags);
static int vz_anchor_link(struct dentry *old_dentry, struct inode *dir,
			  struct dentry *new_dentry);

static inline const char *vz_name(const struct vz_node *n)
{
	return n->path + n->name_off;
}

static inline bool vz_rule_is_dir(const struct vz_rule *r)
{
	return r->flags & (VZ_RULE_DIR | VZ_RULE_VIRTUAL);
}

static inline bool vz_inode_is_proxy(const struct inode *inode)
{
	return inode && (inode->i_op == &vz_file_iops ||
			 inode->i_op == &vz_dir_iops);
}

static inline bool vz_pos_is_virtual(loff_t pos)
{
#ifdef CONFIG_COMPAT
	if (in_compat_syscall())
		return ((u32)pos & 0xFFFF0000U) == VZ_POS_MARK32;
#endif
	return (pos & 0xFFFF000000000000ULL) == VZ_POS_MARK;
}

static inline loff_t vz_pos_make(u32 index)
{
#ifdef CONFIG_COMPAT
	if (in_compat_syscall())
		return (loff_t)(VZ_POS_MARK32 | (index & 0xFFFF));
#endif
	return (loff_t)VZ_POS_MARK | index;
}

static inline u32 vz_pos_index(loff_t pos)
{
#ifdef CONFIG_COMPAT
	if (in_compat_syscall())
		return (u32)pos & 0xFFFF;
#endif
	return (u32)pos;
}

static inline bool vz_uid_bypass(uid_t uid)
{
	int i;

	if (READ_ONCE(vz_block_isolated)) {
		u32 app = (u32)uid % 100000U;

		if (app >= 90000U && app <= 99999U)
			return true;
	}
	for (i = 0; i < vz_bypass_count; i++) {
		u32 u = READ_ONCE(vz_bypass[i]);

		if (u >= (u32)uid)
			return u == (u32)uid;
	}
	return false;
}

/* First matching selector wins; the global fallback is last. */
static struct vz_rule *vz_pick(struct vz_node *node, uid_t uid)
{
	struct vz_rule *r;

	list_for_each_entry(r, &node->rules, link) {
		if (READ_ONCE(r->dead))
			continue;
		if ((u32)uid < r->uid_lo)
			break;
		if ((u32)uid > r->uid_hi)
			continue;
		if (r->deny_lo && (u32)uid >= r->deny_lo && (u32)uid <= r->deny_hi)
			continue;
		return r;
	}
	if (node->global && !READ_ONCE(node->global->dead))
		return node->global;
	return NULL;
}

static struct vz_node *vz_node_find(struct vz_node *dir, const char *name,
				    size_t len)
{
	struct vz_node *n;
	u32 hash = full_name_hash(NULL, name, len);

	list_for_each_entry(n, &dir->children, sibling) {
		if (n->hash == hash && n->name_len == len &&
		    !memcmp(vz_name(n), name, len))
			return n;
	}
	return NULL;
}

static struct vz_anchor *vz_anchor_of_iop(const struct inode_operations *iop)
{
	if (iop && iop->lookup == vz_anchor_lookup)
		return container_of(iop, struct vz_anchor, iops);
	return NULL;
}

static struct vz_anchor *vz_anchor_of_fop(const struct file_operations *fop)
{
	if (!fop)
		return NULL;
	if (fop->iterate_shared == vz_anchor_iterate)
		return container_of(fop, struct vz_anchor, fops);
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 6, 0)
	if (fop->iterate == vz_anchor_iterate)
		return container_of(fop, struct vz_anchor, fops);
#endif
	return NULL;
}

static struct vz_node *vz_anchor_find(struct vz_anchor *a, const char *name,
				      size_t len)
{
	struct vz_node *n;
	u32 hash = full_name_hash(NULL, name, len);

	list_for_each_entry(n, &a->children, sibling) {
		if (n->hash == hash && n->name_len == len &&
		    !memcmp(vz_name(n), name, len))
			return n;
	}
	return NULL;
}

static void vz_mark_dentry(struct dentry *dentry)
{
	typeof(dentry->d_flags) flags;

	spin_lock(&dentry->d_lock);
	dentry->d_op = &vz_dops;
	flags = dentry->d_flags;
	flags &= ~(DCACHE_OP_HASH | DCACHE_OP_COMPARE | DCACHE_OP_DELETE |
		   DCACHE_OP_PRUNE | DCACHE_OP_REAL);
	flags |= DCACHE_OP_REVALIDATE | DCACHE_OP_WEAK_REVALIDATE;
	dentry->d_flags = flags;
	spin_unlock(&dentry->d_lock);
}

/* Directory child provider: either a configured node or a hooked anchor. */
static struct vz_node *vz_child_of(struct inode *dir, const char *name,
				   size_t len)
{
	struct vz_inode *info;
	struct vz_anchor *a;

	if (dir->i_op == &vz_dir_iops) {
		info = dir->i_private;
		return (info && info->node) ? vz_node_find(info->node, name, len) : NULL;
	}
	a = vz_anchor_of_iop(dir->i_op);
	return a ? vz_anchor_find(a, name, len) : NULL;
}

static inline u8 vz_dtype(umode_t mode)
{
	switch (mode & S_IFMT) {
	case S_IFREG:  return DT_REG;
	case S_IFDIR:  return DT_DIR;
	case S_IFLNK:  return DT_LNK;
	case S_IFCHR:  return DT_CHR;
	case S_IFBLK:  return DT_BLK;
	case S_IFIFO:  return DT_FIFO;
	case S_IFSOCK: return DT_SOCK;
	default:       return DT_UNKNOWN;
	}
}

static bool vz_attrs_match(struct inode *inode, struct inode *target)
{
	if (!target || vzm_inode_is_new(inode))
		return true;
	return inode->i_mode == (target->i_mode & ~(S_ISUID | S_ISGID)) &&
	       uid_eq(inode->i_uid, target->i_uid) &&
	       gid_eq(inode->i_gid, target->i_gid);
}

static int vz_inode_test(struct inode *inode, void *data)
{
	struct vz_inode *seed = data;
	struct vz_inode *info;

	if (!vz_inode_is_proxy(inode))
		return 0;
	info = inode->i_private;
	if (!info || info->backing_child != seed->backing_child)
		return 0;
	if (seed->backing_child)
		return info->target_inode == seed->target_inode;
	if (info->rule != seed->rule)
		return 0;
	return vz_attrs_match(inode, seed->target_inode);
}

static void vz_prepare_inode(struct inode *inode, struct vz_inode *info)
{
	struct inode *target = info->target_inode;

	inode->i_private = info;
	if (target) {
		inode->i_ino = target->i_ino;
		inode->i_mode = target->i_mode & ~(S_ISUID | S_ISGID);
		inode->i_size = i_size_read(target);
		inode->i_blocks = target->i_blocks;
		inode->i_uid = target->i_uid;
		inode->i_gid = target->i_gid;
		vzm_sync_inode_times(inode, target);
		if (S_ISREG(inode->i_mode))
			inode->i_mapping = target->i_mapping;
	} else {
		inode->i_ino = info->v_ino;
		inode->i_mode = S_IFDIR | 0755;
		inode->i_size = 4096;
		inode->i_blocks = 8;
		inode->i_uid = GLOBAL_ROOT_UID;
		inode->i_gid = GLOBAL_ROOT_GID;
	}

	if (S_ISDIR(inode->i_mode)) {
		inode->i_op = &vz_dir_iops;
		inode->i_fop = &vz_dir_fops;
	} else {
		inode->i_op = &vz_file_iops;
		inode->i_fop = &vz_file_fops;
	}

	inode->i_flags |= S_NOATIME | S_NOCMTIME | S_NOSEC;
	if (!S_ISLNK(inode->i_mode))
		inode->i_opflags |= IOP_NOFOLLOW;
}

static struct dentry *vz_bind(struct inode *dir, struct dentry *dentry,
			      struct vz_inode *seed, unsigned long key)
{
	struct vz_inode *info;
	struct inode *inode;
	struct dentry *res;

	inode = iget5_locked(dir->i_sb, key, vz_inode_test, NULL, seed);
	if (!inode)
		return ERR_PTR(-ENOMEM);

	if (vzm_inode_is_new(inode)) {
		info = kmemdup(seed, sizeof(*info), GFP_KERNEL);
		if (!info) {
			iget_failed(inode);
			return ERR_PTR(-ENOMEM);
		}
		if (seed->target.dentry)
			path_get(&info->target);
		vz_prepare_inode(inode, info);
		unlock_new_inode(inode);
	}

	res = d_splice_alias(inode, dentry);
	if (IS_ERR(res)) {
		iput(inode);
		return res;
	}
	vz_mark_dentry(res ? res : dentry);
	return res;
}

static struct dentry *vz_materialize(struct inode *dir, struct dentry *dentry,
				     struct vz_node *node, struct vz_rule *rule,
				     unsigned int flags)
{
	struct vz_inode seed = {
		.rule = rule,
		.node = vz_rule_is_dir(rule) ? node : NULL,
		.target = rule->target,
		.target_inode = rule->target_inode,
		.v_ino = node->v_ino,
		.opaque = rule->flags & VZ_RULE_OPAQUE,
	};

	if (rule->flags & VZ_RULE_WHITEOUT) {
		d_add(dentry, NULL);
		vz_mark_dentry(dentry);
		return NULL;
	}
	if (flags & LOOKUP_RENAME_TARGET)
		return ERR_PTR(-EPERM);
	return vz_bind(dir, dentry, &seed, (unsigned long)rule);
}

static struct dentry *vz_materialize_backing(struct inode *dir,
					     struct dentry *dentry,
					     struct path *path)
{
	struct inode *inode = d_backing_inode(path->dentry);
	struct vz_inode seed;
	struct dentry *res;

	if (!inode) {
		path_put(path);
		d_add(dentry, NULL);
		vz_mark_dentry(dentry);
		return NULL;
	}
	if (vz_inode_is_proxy(inode)) {
		struct vz_inode *info = inode->i_private;
		struct path inner;

		if (!info || !info->target.dentry) {
			path_put(path);
			return ERR_PTR(-ELOOP);
		}
		inner = info->target;
		path_get(&inner);
		path_put(path);
		*path = inner;
		inode = d_backing_inode(path->dentry);
		if (!inode) {
			path_put(path);
			d_add(dentry, NULL);
			vz_mark_dentry(dentry);
			return NULL;
		}
	}

	seed = (struct vz_inode){
		.backing_child = true,
		.target = *path,
		.target_inode = inode,
		.v_ino = inode->i_ino,
	};
	res = vz_bind(dir, dentry, &seed, (unsigned long)inode);
	path_put(path);
	return res;
}

static struct dentry *vz_proxy_lookup(struct inode *dir, struct dentry *dentry,
				      unsigned int flags)
{
	struct vz_inode *info = dir->i_private;
	struct dentry *child;
	struct vz_node *node;
	struct vz_rule *rule;
	struct path path;
	uid_t uid = current_fsuid().val;
	bool bypass = vz_uid_bypass(uid);

	if (info && !bypass && info->node) {
		node = vz_node_find(info->node, dentry->d_name.name,
				    dentry->d_name.len);
		if (node && (rule = vz_pick(node, uid)))
			return vz_materialize(dir, dentry, node, rule, flags);
	}

	if (!info || (!bypass && info->opaque) || !info->target.dentry)
		goto negative;

	child = vzm_lookup_one_len_unlocked(dentry->d_name.name,
					    info->target.dentry,
					    dentry->d_name.len);
	if (IS_ERR(child))
		return child;
	if (d_is_negative(child)) {
		dput(child);
		goto negative;
	}

	path = (struct path){ .mnt = info->target.mnt, .dentry = child };
	path_get(&path);
	dput(child);
	return vz_materialize_backing(dir, dentry, &path);

negative:
	d_add(dentry, NULL);
	vz_mark_dentry(dentry);
	return NULL;
}

static struct dentry *vz_anchor_lookup(struct inode *dir,
				       struct dentry *dentry,
				       unsigned int flags)
{
	struct vz_anchor *anchor = container_of(dir->i_op, struct vz_anchor, iops);
	struct vz_node *node;
	struct vz_rule *rule;
	uid_t uid = current_fsuid().val;

	if (!vz_uid_bypass(uid)) {
		node = vz_anchor_find(anchor, dentry->d_name.name,
				      dentry->d_name.len);
		if (node && (rule = vz_pick(node, uid)))
			return vz_materialize(dir, dentry, node, rule, flags);
	}
	if (anchor->real_iops && anchor->real_iops->lookup)
		return anchor->real_iops->lookup(dir, dentry, flags);
	return ERR_PTR(-EOPNOTSUPP);
}

struct vz_iter_ctx {
	struct dir_context ctx;
	struct dir_context *outer;
	struct vz_node *node;
	struct vz_anchor *anchor;
	uid_t uid;
	bool bypass;
	bool full;
};

static struct vz_node *vz_iter_child(struct vz_iter_ctx *it, const char *name,
				     size_t len)
{
	return it->node ? vz_node_find(it->node, name, len)
			: vz_anchor_find(it->anchor, name, len);
}

static VZM_ACTOR_RET vz_filter_actor(struct dir_context *ctx, const char *name,
				     int len, loff_t off, u64 ino,
				     unsigned int type)
{
	struct vz_iter_ctx *it = container_of(ctx, struct vz_iter_ctx, ctx);
	VZM_ACTOR_RET ret;

	if (!it->bypass && len > 0 &&
	    !(len <= 2 && name[0] == '.' && (len == 1 || name[1] == '.'))) {
		struct vz_node *child = vz_iter_child(it, name, (size_t)len);

		if (child && vz_pick(child, it->uid)) {
			ctx->pos = off;
			return VZM_ACTOR_CONTINUE;
		}
	}

	it->outer->pos = ctx->pos;
	ret = it->outer->actor(it->outer, name, len, off, ino, type);
	ctx->pos = it->outer->pos;
	if (ret != VZM_ACTOR_CONTINUE)
		it->full = true;
	return ret;
}

static bool vz_emit_children(struct dir_context *ctx, struct vz_node *node,
			     struct vz_anchor *anchor, uid_t uid,
			     bool bypass)
{
	struct list_head *head = node ? &node->children : &anchor->children;
	struct vz_node *child;
	u32 index = vz_pos_is_virtual(ctx->pos) ? vz_pos_index(ctx->pos) : 0;
	u32 i = 0;

	if (bypass)
		return true;

	list_for_each_entry(child, head, sibling) {
		struct vz_rule *rule;
		struct inode *target;

		if (i < index) {
			i++;
			continue;
		}
		rule = vz_pick(child, uid);
		if (!rule || (rule->flags & VZ_RULE_WHITEOUT)) {
			i++;
			continue;
		}
		target = rule->target_inode;
		ctx->pos = vz_pos_make(i);
		if (!dir_emit(ctx, vz_name(child), child->name_len,
			      target ? target->i_ino : child->v_ino,
			      target ? vz_dtype(target->i_mode) : DT_DIR))
			return false;
		i++;
	}
	ctx->pos = vz_pos_make(i);
	return true;
}

static int vz_iterate(struct file *file, struct dir_context *ctx,
		      const struct file_operations *fop, struct file *real,
		      struct vz_node *node, struct vz_anchor *anchor,
		      const struct path *backing, bool opaque, bool forward,
		      uid_t uid, bool bypass)
{
	int res;

	if (forward)
		return (fop && real) ? vzm_call_iterate(real, ctx, fop) : -ENOTDIR;

	if (!vz_pos_is_virtual(ctx->pos)) {
		if (bypass) {
			if (fop && real)
				return vzm_call_iterate(real, ctx, fop);
			if (ctx->pos < 2)
				dir_emit_dots(file, ctx);
			return 0;
		}
		if (!backing || opaque) {
			if (ctx->pos < 2 && !dir_emit_dots(file, ctx))
				return 0;
			ctx->pos = vz_pos_make(0);
		} else {
			struct vz_iter_ctx it = {
				.ctx = { .actor = vz_filter_actor, .pos = ctx->pos },
				.outer = ctx,
				.node = node,
				.anchor = anchor,
				.uid = uid,
				.bypass = bypass,
			};

			res = (fop && real)
				? vzm_call_iterate(real, &it.ctx, fop) : -ENOTDIR;
			ctx->pos = it.ctx.pos;
			if (res < 0 || it.full)
				return res;
			ctx->pos = vz_pos_make(0);
		}
	}

	vz_emit_children(ctx, node, anchor, uid, bypass);
	return 0;
}

static int vz_anchor_iterate(struct file *file, struct dir_context *ctx)
{
	struct vz_anchor *anchor = vz_anchor_of_fop(file->f_op);

	if (!anchor)
		return -ENOTDIR;
	return vz_iterate(file, ctx, anchor->real_fops, file, NULL, anchor,
			  &anchor->path, false, false,
			  current_fsuid().val, vz_uid_bypass(current_fsuid().val));
}

static int vz_dir_iterate(struct file *file, struct dir_context *ctx)
{
	struct vz_inode *info = file_inode(file)->i_private;
	struct file *real = file->private_data;
	uid_t uid = current_fsuid().val;

	if (!info)
		return -ENODEV;
	return vz_iterate(file, ctx, real ? real->f_op : NULL, real, info->node,
			  NULL, info->target.dentry ? &info->target : NULL,
			  info->opaque, info->backing_child,
			  uid, vz_uid_bypass(uid));
}

static int vz_open(struct inode *inode, struct file *file)
{
	struct vz_inode *info = inode->i_private;
	struct file *real;

	if (!info)
		return -ENODEV;
	if (!info->target.dentry) {
		file->private_data = NULL;
		return 0;
	}

	real = dentry_open(&info->target,
			   file->f_flags & ~(O_CREAT | O_EXCL | O_NOCTTY),
			   file->f_cred);
	if (IS_ERR(real))
		return PTR_ERR(real);

	file->private_data = real;
	if (!S_ISDIR(inode->i_mode))
		i_size_write(inode, i_size_read(file_inode(real)));
	return 0;
}

static int vz_release(struct inode *inode, struct file *file)
{
	struct file *real = file->private_data;

	if (real)
		fput(real);
	file->private_data = NULL;
	return 0;
}

static loff_t vz_llseek(struct file *file, loff_t offset, int whence)
{
	struct file *real = file->private_data;
	loff_t pos;

	if (!real)
		return -EINVAL;

	switch (whence) {
	case SEEK_SET:
		pos = offset;
		break;
	case SEEK_CUR:
		pos = file->f_pos + offset;
		break;
	case SEEK_END:
		pos = i_size_read(file_inode(real)) + offset;
		break;
	case SEEK_DATA:
	case SEEK_HOLE:
		pos = vfs_llseek(real, offset, whence);
		if (pos < 0)
			return pos;
		break;
	default:
		return -EINVAL;
	}
	if (pos < 0)
		return -EINVAL;
	file->f_pos = pos;
	return pos;
}

static ssize_t vz_read_iter(struct kiocb *iocb, struct iov_iter *to)
{
	struct file *file = iocb->ki_filp;
	struct file *real = file->private_data;
	ssize_t ret;

	if (!real || !real->f_op->read_iter)
		return -EINVAL;
	if (unlikely(!is_sync_kiocb(iocb) && (iocb->ki_flags & IOCB_DIRECT)))
		return -EOPNOTSUPP;

	iocb->ki_filp = real;
	ret = real->f_op->read_iter(iocb, to);
	iocb->ki_filp = file;
	return ret;
}

static ssize_t vz_write_iter(struct kiocb *iocb, struct iov_iter *from)
{
	struct file *file = iocb->ki_filp;
	struct file *real = file->private_data;
	ssize_t ret;

	if (!real || !real->f_op->write_iter)
		return -EINVAL;
	if (unlikely(!is_sync_kiocb(iocb) && (iocb->ki_flags & IOCB_DIRECT)))
		return -EOPNOTSUPP;

	iocb->ki_filp = real;
	ret = real->f_op->write_iter(iocb, from);
	iocb->ki_filp = file;
	if (ret > 0)
		i_size_write(file_inode(file), i_size_read(file_inode(real)));
	return ret;
}

static int vz_mmap(struct file *file, struct vm_area_struct *vma)
{
	return generic_file_mmap(file, vma);
}

static long vz_unlocked_ioctl(struct file *file, unsigned int cmd,
			      unsigned long arg)
{
	struct file *real = file->private_data;

	if (!real || !real->f_op->unlocked_ioctl)
		return -ENOTTY;
	return real->f_op->unlocked_ioctl(real, cmd, arg);
}

#ifdef CONFIG_COMPAT
static long vz_compat_ioctl(struct file *file, unsigned int cmd,
			    unsigned long arg)
{
	struct file *real = file->private_data;

	if (!real || !real->f_op->compat_ioctl)
		return -ENOTTY;
	return real->f_op->compat_ioctl(real, cmd, arg);
}
#endif

static ssize_t vz_splice_read(struct file *in, loff_t *ppos,
			      struct pipe_inode_info *pipe, size_t len,
			      unsigned int flags)
{
	struct file *real = in->private_data;

	if (!real || !real->f_op->splice_read)
		return -EINVAL;
	return real->f_op->splice_read(real, ppos, pipe, len, flags);
}

static ssize_t vz_splice_write(struct pipe_inode_info *pipe, struct file *out,
			       loff_t *ppos, size_t len, unsigned int flags)
{
	struct file *real = out->private_data;

	if (!real || !real->f_op->splice_write)
		return -EINVAL;
	return real->f_op->splice_write(pipe, real, ppos, len, flags);
}

static int vz_fsync(struct file *file, loff_t start, loff_t end, int datasync)
{
	struct file *real = file->private_data;

	if (!real || !real->f_op->fsync)
		return -EINVAL;
	return real->f_op->fsync(real, start, end, datasync);
}

static ssize_t vz_listxattr(struct dentry *dentry, char *buffer, size_t size)
{
	struct inode *inode = d_backing_inode(dentry);
	struct vz_inode *info;
	struct inode *target;

	if (!inode || !(info = inode->i_private))
		return -EIO;
	if (!info->target.dentry)
		return 0;
	target = d_backing_inode(info->target.dentry);
	if (!target || !target->i_op->listxattr)
		return 0;
	return target->i_op->listxattr(info->target.dentry, buffer, size);
}

static int vz_getattr(IDMAP_ARG const struct path *path, struct kstat *stat,
		      u32 request_mask, unsigned int query_flags)
{
	struct inode *inode = d_backing_inode(path->dentry);
	struct vz_inode *info;
	int ret = 0;

	if (!inode || !(info = inode->i_private))
		return -EIO;

	if (!info->target.dentry) {
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 6, 0)
		generic_fillattr(IDMAP_CALL request_mask, inode, stat);
#else
		generic_fillattr(IDMAP_CALL inode, stat);
#endif
	} else {
		ret = vfs_getattr_nosec(&info->target, stat, request_mask,
					query_flags);
	}
	if (ret)
		return ret;

	stat->ino = inode->i_ino;
	stat->dev = inode->i_sb->s_dev;
	stat->mode &= ~(S_ISUID | S_ISGID);
	return 0;
}

static int vz_setattr(IDMAP_ARG struct dentry *dentry, struct iattr *attr)
{
	struct inode *inode = d_inode(dentry);
	struct vz_inode *info = inode->i_private;
	struct inode *target;
	int ret;

	if (!info)
		return -EIO;
	if (!info->target.dentry)
		return 0;
	target = d_backing_inode(info->target.dentry);
	if (!target)
		return -EIO;

	inode_lock(target);
	ret = notify_change(IDMAP_CALL info->target.dentry, attr, NULL);
	inode_unlock(target);

	if (!ret) {
		if (attr->ia_valid & ATTR_SIZE)
			i_size_write(inode, i_size_read(target));
		if (attr->ia_valid & ATTR_MODE)
			inode->i_mode = target->i_mode & ~(S_ISUID | S_ISGID);
		if (attr->ia_valid & ATTR_UID)
			inode->i_uid = target->i_uid;
		if (attr->ia_valid & ATTR_GID)
			inode->i_gid = target->i_gid;
		vzm_sync_inode_times(inode, target);
	}
	return ret;
}

static const char *vz_get_link(struct dentry *dentry, struct inode *inode,
			       struct delayed_call *done)
{
	struct vz_inode *info = inode->i_private;
	struct inode *target;

	if (!info || !info->target.dentry)
		return ERR_PTR(-ECHILD);
	target = d_backing_inode(info->target.dentry);
	if (target && target->i_op->get_link)
		return target->i_op->get_link(dentry ? info->target.dentry : NULL,
					      target, done);
	return ERR_PTR(-EINVAL);
}

static int vz_revalidate_common(struct inode *parent, const struct qstr *name,
				struct dentry *dentry, unsigned int flags,
				bool weak)
{
	struct inode *inode = READ_ONCE(dentry->d_inode);
	struct vz_node *node;
	struct vz_rule *rule = NULL;
	uid_t uid = current_fsuid().val;

	if (!parent)
		return 1;
	node = vz_child_of(parent, name->name, name->len);
	if (!vz_uid_bypass(uid) && node)
		rule = vz_pick(node, uid);

	if (inode && vz_inode_is_proxy(inode)) {
		struct vz_inode *info = READ_ONCE(inode->i_private);

		if (info && info->backing_child)
			return 1;
		if (rule && !(rule->flags & VZ_RULE_WHITEOUT) && info &&
		    info->rule == rule)
			return 1;
		goto stale;
	}

	if (rule) {
		if ((rule->flags & VZ_RULE_WHITEOUT) && inode)
			goto stale;
		if (!(rule->flags & VZ_RULE_WHITEOUT))
			goto stale;
	}
	return 1;

stale:
	if (flags & LOOKUP_RCU)
		return -ECHILD;
	d_drop(dentry);
	return weak ? -ESTALE : 0;
}

static int vz_d_weak_revalidate(struct dentry *dentry, unsigned int flags)
{
	struct dentry *parent = READ_ONCE(dentry->d_parent);

	return vz_revalidate_common(parent ? d_inode(parent) : NULL,
				    &dentry->d_name, dentry, flags, true);
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 14, 0)
static int vz_d_revalidate(struct inode *parent, const struct qstr *name,
			   struct dentry *dentry, unsigned int flags)
{
	return vz_revalidate_common(parent, name, dentry, flags, false);
}
#else
static int vz_d_revalidate(struct dentry *dentry, unsigned int flags)
{
	struct dentry *parent = READ_ONCE(dentry->d_parent);

	return vz_revalidate_common(parent ? d_inode(parent) : NULL,
				    &dentry->d_name, dentry, flags, false);
}
#endif

static const struct dentry_operations vz_dops = {
	.d_revalidate = vz_d_revalidate,
	.d_weak_revalidate = vz_d_weak_revalidate,
};

static const struct file_operations vz_file_fops = {
	.owner = THIS_MODULE,
	.llseek = vz_llseek,
	.open = vz_open,
	.release = vz_release,
	.read_iter = vz_read_iter,
	.write_iter = vz_write_iter,
	.mmap = vz_mmap,
	.unlocked_ioctl = vz_unlocked_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = vz_compat_ioctl,
#endif
	.splice_read = vz_splice_read,
	.splice_write = vz_splice_write,
	.fsync = vz_fsync,
};

static const struct inode_operations vz_file_iops = {
	.getattr = vz_getattr,
	.setattr = vz_setattr,
	.listxattr = vz_listxattr,
	.get_link = vz_get_link,
};

static const struct inode_operations vz_dir_iops = {
	.lookup = vz_proxy_lookup,
	.getattr = vz_getattr,
	.setattr = vz_setattr,
	.listxattr = vz_listxattr,
};

static const struct file_operations vz_dir_fops = {
	.owner = THIS_MODULE,
	.open = vz_open,
	.release = vz_release,
	.llseek = default_llseek,
	.read = generic_read_dir,
	.iterate_shared = vz_dir_iterate,
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 6, 0)
	.iterate = vz_dir_iterate,
#endif
};

static int vz_xattr_get_common(const struct xattr_handler *handler,
			       struct dentry *dentry, struct inode *inode,
			       const char *name, void *buffer, size_t size,
			       int flags)
{
	struct vz_xattr *x = container_of(handler, struct vz_xattr, fake);

	if (vz_inode_is_proxy(inode)) {
		struct vz_inode *info = inode->i_private;
		struct inode *target;

		if (!info || !info->target.dentry ||
		    !(target = d_backing_inode(info->target.dentry)))
			return -ENODATA;
#if VZM_XATTR_GET_FLAGS
		return __vfs_getxattr(info->target.dentry, target,
				      xattr_full_name(handler, name), buffer,
				      size, flags);
#else
		return __vfs_getxattr(info->target.dentry, target,
				      xattr_full_name(handler, name), buffer,
				      size);
#endif
	}
	if (!x->orig->get)
		return -EOPNOTSUPP;
#if VZM_XATTR_GET_FLAGS
	return x->orig->get(x->orig, dentry, inode, name, buffer, size, flags);
#else
	return x->orig->get(x->orig, dentry, inode, name, buffer, size);
#endif
}

#if VZM_XATTR_GET_FLAGS
static int vz_xattr_get(const struct xattr_handler *handler,
			struct dentry *dentry, struct inode *inode,
			const char *name, void *buffer, size_t size, int flags)
{
	return vz_xattr_get_common(handler, dentry, inode, name, buffer, size,
				   flags);
}
#else
static int vz_xattr_get(const struct xattr_handler *handler,
			struct dentry *dentry, struct inode *inode,
			const char *name, void *buffer, size_t size)
{
	return vz_xattr_get_common(handler, dentry, inode, name, buffer, size, 0);
}
#endif

#ifdef VZM_XATTR_HAS__GET
static int vz_xattr__get(const struct xattr_handler *handler,
			 struct dentry *dentry, struct inode *inode,
			 const char *name, void *buffer, size_t size)
{
	struct vz_xattr *x = container_of(handler, struct vz_xattr, fake);

	if (vz_inode_is_proxy(inode)) {
		struct vz_inode *info = inode->i_private;
		struct inode *target;

		if (!info || !info->target.dentry ||
		    !(target = d_backing_inode(info->target.dentry)))
			return -ENODATA;
		return __vfs_getxattr(info->target.dentry, target,
				      xattr_full_name(handler, name), buffer, size);
	}
	if (x->orig->__get)
		return x->orig->__get(x->orig, dentry, inode, name, buffer, size);
	return x->orig->get(x->orig, dentry, inode, name, buffer, size);
}
#endif

static int vz_xattr_set(const struct xattr_handler *handler, IDMAP_ARG
			struct dentry *dentry, struct inode *inode,
			const char *name, const void *value, size_t size,
			int flags)
{
	struct vz_xattr *x = container_of(handler, struct vz_xattr, fake);

	if (vz_inode_is_proxy(inode)) {
		struct vz_inode *info = inode->i_private;
		struct inode *target;
		const char *full;

		if (!info || !info->target.dentry ||
		    !(target = d_backing_inode(info->target.dentry)))
			return -ENODATA;
		if (sb_rdonly(target->i_sb))
			return -EROFS;
		full = xattr_full_name(handler, name);
		if (value)
			return vfs_setxattr(IDMAP_PATH(info->target)
					    info->target.dentry, full, value,
					    size, flags);
		return vfs_removexattr(IDMAP_PATH(info->target)
				       info->target.dentry, full);
	}
	return x->orig->set(x->orig, IDMAP_CALL dentry, inode, name, value,
			    size, flags);
}

static bool vz_is_kernfs(const struct super_block *sb)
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

static struct vz_sb *vz_sb_of(struct super_block *sb)
{
	struct vz_sb *s;

	list_for_each_entry(s, &vz_sbs, link)
		if (s->sb == sb)
			return s;
	return NULL;
}

static int vz_sb_install(struct super_block *sb)
{
	struct vz_sb *s;
	int count = 0;
	int i;

	s = vz_sb_of(sb);
	if (s)
		return 0;

	s = kzalloc(sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	s->sb = sb;
	s->real_sop = sb->s_op;
	s->kernfs = vz_is_kernfs(sb);

	/*
	 * shortcut: kernfs superblocks keep their own s_op. Proxy inodes on
	 * such a filesystem would not be reclaimed by us; redirection into
	 * sysfs/procfs is an unusual configuration.
	 */
	if (!s->kernfs && sb->s_op) {
		s->sop = *sb->s_op;
		s->sop.put_super = vz_put_super;
		s->sop.drop_inode = vz_drop_inode;
		s->sop.evict_inode = vz_evict_inode;
		smp_store_release(&sb->s_op, &s->sop);
		s->sop_hooked = true;

		if (sb->s_export_op && sb->s_export_op->encode_fh) {
			s->real_export = sb->s_export_op;
			s->export = *sb->s_export_op;
			s->export.encode_fh = vz_encode_fh;
			smp_store_release(&sb->s_export_op, &s->export);
			s->export_hooked = true;
		}
	}

	if (sb->s_xattr) {
		while (sb->s_xattr[count])
			count++;
		s->xattr = kcalloc(count, sizeof(*s->xattr), GFP_KERNEL);
		s->fake_xattr = kcalloc(count + 1, sizeof(*s->fake_xattr),
					GFP_KERNEL);
		if (!s->xattr || !s->fake_xattr) {
			kfree(s->xattr);
			kfree(s->fake_xattr);
			if (s->sop_hooked)
				smp_store_release(&sb->s_op, s->real_sop);
			if (s->export_hooked)
				smp_store_release(&sb->s_export_op, s->real_export);
			kfree(s);
			return -ENOMEM;
		}
		s->real_xattr = sb->s_xattr;
		s->xattr_count = count;
		for (i = 0; i < count; i++) {
			const struct xattr_handler *orig = sb->s_xattr[i];

			s->xattr[i].orig = orig;
			s->xattr[i].fake = *orig;
			if (s->xattr[i].fake.get)
				s->xattr[i].fake.get = vz_xattr_get;
			if (s->xattr[i].fake.set)
				s->xattr[i].fake.set = vz_xattr_set;
			s->fake_xattr[i] = &s->xattr[i].fake;
		}
		smp_store_release(&sb->s_xattr,
				  (typeof(sb->s_xattr))s->fake_xattr);
		s->xattr_hooked = true;
	}

	list_add_tail(&s->link, &vz_sbs);
	return 0;
}

static void vz_sb_restore(struct vz_sb *s)
{
	struct super_block *sb = s->sb;

	if (!sb)
		return;
	if (s->sop_hooked && READ_ONCE(sb->s_op) == &s->sop)
		smp_store_release(&sb->s_op, s->real_sop);
	if (s->export_hooked && READ_ONCE(sb->s_export_op) == &s->export)
		smp_store_release(&sb->s_export_op, s->real_export);
	if (s->xattr_hooked &&
	    READ_ONCE(sb->s_xattr) == (typeof(sb->s_xattr))s->fake_xattr)
		smp_store_release(&sb->s_xattr, s->real_xattr);
	s->sb = NULL;
}

static int vz_encode_fh(struct inode *inode, __u32 *fh, int *max_len,
			struct inode *parent)
{
	struct vz_sb *s = vz_sb_of(inode->i_sb);

	if (vz_inode_is_proxy(inode))
		return -ESTALE;
	if (!s || !s->real_export || !s->real_export->encode_fh)
		return -EOPNOTSUPP;
	return s->real_export->encode_fh(inode, fh, max_len, parent);
}

static int vz_drop_inode(struct inode *inode)
{
	struct vz_sb *s;

	if (vz_inode_is_proxy(inode))
		return 1;
	s = vz_sb_of(inode->i_sb);
	if (s && s->real_sop && s->real_sop->drop_inode)
		return s->real_sop->drop_inode(inode);
	return !inode->i_nlink || inode_unhashed(inode);
}

static void vz_evict_inode(struct inode *inode)
{
	struct vz_sb *s = vz_sb_of(inode->i_sb);
	struct vz_anchor *anchor;

	if (vz_inode_is_proxy(inode)) {
		struct vz_inode *info = inode->i_private;

		WRITE_ONCE(inode->i_private, NULL);
		if (info) {
			if (info->target.dentry)
				path_put(&info->target);
			kfree_rcu(info, rcu);
		}
		truncate_inode_pages_final(&inode->i_data);
		clear_inode(inode);
		return;
	}

	anchor = vz_anchor_of_iop(READ_ONCE(inode->i_op));
	if (anchor) {
		struct vz_node *n;

		if (inode->i_op == &anchor->iops)
			inode->i_op = anchor->real_iops;
		if (inode->i_fop == &anchor->fops)
			inode->i_fop = anchor->real_fops;
		list_del(&anchor->link);
		list_for_each_entry(n, &vz_nodes, all)
			if (n->anchor == anchor)
				n->anchor = NULL;
		anchor->inode = NULL;
		anchor->installed = false;
		path_put(&anchor->path);
		kfree_rcu(anchor, rcu);
	}

	if (s && s->real_sop && s->real_sop->evict_inode) {
		s->real_sop->evict_inode(inode);
	} else {
		truncate_inode_pages_final(&inode->i_data);
		clear_inode(inode);
	}
}

static void vz_put_super(struct super_block *sb)
{
	struct vz_sb *s = vz_sb_of(sb);

	if (s)
		vz_sb_restore(s);
	if (s && s->real_sop && s->real_sop->put_super)
		s->real_sop->put_super(sb);
}

static int vz_install_anchor(struct vz_anchor *anchor)
{
	struct inode *inode = anchor->inode;

	anchor->real_iops = inode->i_op;
	anchor->real_fops = inode->i_fop;
	if (!anchor->real_iops || !anchor->real_iops->lookup)
		return -EOPNOTSUPP;

	anchor->iops = *anchor->real_iops;
	anchor->iops.lookup = vz_anchor_lookup;
	if (anchor->real_iops->unlink)
		anchor->iops.unlink = vz_anchor_unlink;
	if (anchor->real_iops->rmdir)
		anchor->iops.rmdir = vz_anchor_rmdir;
	if (anchor->real_iops->rename)
		anchor->iops.rename = vz_anchor_rename;
	if (anchor->real_iops->link)
		anchor->iops.link = vz_anchor_link;

	if (anchor->real_fops) {
		anchor->fops = *anchor->real_fops;
		anchor->fops.owner = THIS_MODULE;
		if (anchor->real_fops->iterate_shared)
			anchor->fops.iterate_shared = vz_anchor_iterate;
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 6, 0)
		if (anchor->real_fops->iterate)
			anchor->fops.iterate = vz_anchor_iterate;
#endif
	}

	smp_store_release(&inode->i_op, &anchor->iops);
	if (anchor->real_fops)
		smp_store_release(&inode->i_fop, &anchor->fops);
	anchor->installed = true;
	return 0;
}

static void vz_uninstall_anchor(struct vz_anchor *anchor)
{
	struct inode *inode = anchor->inode;

	if (!anchor->installed || !inode)
		return;
	if (inode->i_op == &anchor->iops)
		smp_store_release(&inode->i_op, anchor->real_iops);
	if (inode->i_fop == &anchor->fops)
		smp_store_release(&inode->i_fop, anchor->real_fops);
	anchor->installed = false;
}

static int vz_anchor_unlink(struct inode *dir, struct dentry *dentry)
{
	struct vz_anchor *anchor = vz_anchor_of_iop(dir->i_op);
	struct inode *inode = d_inode(dentry);

	if (inode && vz_inode_is_proxy(inode)) {
		struct vz_inode *info = inode->i_private;

		if (!vz_uid_bypass(current_fsuid().val) && info &&
		    info->rule && !info->backing_child) {
			WRITE_ONCE(info->rule->dead, true);
			d_drop(dentry);
			return 0;
		}
	}
	if (anchor && anchor->real_iops && anchor->real_iops->unlink)
		return anchor->real_iops->unlink(dir, dentry);
	return -EPERM;
}

static int vz_anchor_rmdir(struct inode *dir, struct dentry *dentry)
{
	struct vz_anchor *anchor = vz_anchor_of_iop(dir->i_op);
	struct inode *inode = d_inode(dentry);

	if (inode && vz_inode_is_proxy(inode))
		return -EPERM;
	if (anchor && anchor->real_iops && anchor->real_iops->rmdir)
		return anchor->real_iops->rmdir(dir, dentry);
	return -EPERM;
}

static int vz_anchor_rename(IDMAP_ARG struct inode *old_dir,
			    struct dentry *old_dentry, struct inode *new_dir,
			    struct dentry *new_dentry, unsigned int flags)
{
	struct vz_anchor *anchor = vz_anchor_of_iop(old_dir->i_op);
	struct inode *old_inode = d_inode(old_dentry);
	struct inode *new_inode = d_inode(new_dentry);

	if ((old_inode && vz_inode_is_proxy(old_inode)) ||
	    (new_inode && vz_inode_is_proxy(new_inode)))
		return -EPERM;
	if (anchor && anchor->real_iops && anchor->real_iops->rename)
		return anchor->real_iops->rename(IDMAP_CALL old_dir,
						 old_dentry, new_dir,
						 new_dentry, flags);
	return -EPERM;
}

static int vz_anchor_link(struct dentry *old_dentry, struct inode *dir,
			  struct dentry *new_dentry)
{
	struct vz_anchor *anchor = vz_anchor_of_iop(dir->i_op);
	struct inode *inode = d_inode(old_dentry);

	if (inode && vz_inode_is_proxy(inode))
		return -EPERM;
	if (anchor && anchor->real_iops && anchor->real_iops->link)
		return anchor->real_iops->link(old_dentry, dir, new_dentry);
	return -EPERM;
}

struct vz_spec {
	struct list_head link;
	char *vpath;
	char *rpath;
	u32 uid_lo;
	u32 uid_hi;
	u32 deny_lo;
	u32 deny_hi;
	u16 flags;
};

static LIST_HEAD(vz_specs);

static char *vz_clean_path(const char *src)
{
	char *out, *p;
	size_t len = strlen(src);

	if (!len || src[0] != '/' || len >= PATH_MAX)
		return NULL;
	while (len > 1 && src[len - 1] == '/')
		len--;
	out = kstrndup(src, len, GFP_KERNEL);
	if (!out)
		return NULL;

	for (p = out; *p; ) {
		char *start = p;
		size_t n;

		while (*p && *p != '/')
			p++;
		n = p - start;
		if ((n == 1 && start[0] == '.') ||
		    (n == 2 && start[0] == '.' && start[1] == '.')) {
			kfree(out);
			return NULL;
		}
		if (*p)
			p++;
	}
	return out;
}

static int vz_bypass_add(u32 uid)
{
	u32 *array;
	int i;

	for (i = 0; i < vz_bypass_count; i++)
		if (vz_bypass[i] == uid)
			return 0;

	array = krealloc(vz_bypass, (vz_bypass_count + 1) * sizeof(*array),
			 GFP_KERNEL);
	if (!array)
		return -ENOMEM;
	vz_bypass = array;
	i = vz_bypass_count;
	while (i > 0 && vz_bypass[i - 1] > uid) {
		vz_bypass[i] = vz_bypass[i - 1];
		i--;
	}
	vz_bypass[i] = uid;
	vz_bypass_count++;
	return 0;
}

static int vz_uid_range(char *s, u32 *lo, u32 *hi, u32 *deny_lo, u32 *deny_hi)
{
	u32 dlo = 0, dhi = 0;
	char *bang = strchr(s, '!');
	char *dash;

	if (bang) {
		*bang++ = '\0';
		dash = strchr(bang, '-');
		if (dash) {
			*dash++ = '\0';
			if (kstrtouint(bang, 10, &dlo) ||
			    kstrtouint(dash, 10, &dhi))
				return -EINVAL;
		} else {
			if (kstrtouint(bang, 10, &dlo))
				return -EINVAL;
			dhi = dlo;
		}
		if (!dlo || dlo > dhi)
			return -EINVAL;
	}

	if (!strcmp(s, "global") || !strcmp(s, "all") || !strcmp(s, "*")) {
		*lo = *hi = 0;
		return bang ? -EINVAL : 0;
	}

	dash = strchr(s, '-');
	if (dash) {
		*dash++ = '\0';
		if (kstrtouint(s, 10, lo) || kstrtouint(dash, 10, hi))
			return -EINVAL;
	} else {
		if (kstrtouint(s, 10, lo))
			return -EINVAL;
		*hi = *lo;
	}
	if (*lo > *hi)
		return -EINVAL;
	if (bang && (dlo < *lo || dhi > *hi))
		return -EINVAL;
	*deny_lo = dlo;
	*deny_hi = dhi;
	return 0;
}

static int vz_spec_add(const char *vpath, const char *rpath, u16 flags,
		       u32 lo, u32 hi, u32 dlo, u32 dhi)
{
	struct vz_spec *spec = kzalloc(sizeof(*spec), GFP_KERNEL);

	if (!spec)
		return -ENOMEM;
	spec->vpath = vz_clean_path(vpath);
	if (!spec->vpath)
		goto invalid;
	if (rpath) {
		spec->rpath = vz_clean_path(rpath);
		if (!spec->rpath)
			goto invalid;
	}
	spec->flags = flags;
	spec->uid_lo = lo;
	spec->uid_hi = hi;
	spec->deny_lo = dlo;
	spec->deny_hi = dhi;
	list_add_tail(&spec->link, &vz_specs);
	return 0;

invalid:
	kfree(spec->vpath);
	kfree(spec->rpath);
	kfree(spec);
	return -EINVAL;
}

static int vz_config_line(char **tok, int nt)
{
	u32 lo = 0, hi = 0, dlo = 0, dhi = 0;

	if (nt == 2 && !strcmp(tok[0], "block_isolated")) {
		u32 on;

		if (kstrtouint(tok[1], 10, &on) || on > 1)
			return -EINVAL;
		WRITE_ONCE(vz_block_isolated, on != 0);
		return 0;
	}
	if (nt == 2 && !strcmp(tok[0], "uid")) {
		u32 uid;

		if (kstrtouint(tok[1], 10, &uid))
			return -EINVAL;
		return vz_bypass_add(uid);
	}
	if (nt < 3)
		return -EINVAL;
	if (vz_uid_range(tok[1], &lo, &hi, &dlo, &dhi))
		return -EINVAL;

	if (!strcmp(tok[0], "redirect")) {
		u16 flags = 0;

		if (nt != 4 && nt != 5)
			return -EINVAL;
		if (nt == 5) {
			if (strcmp(tok[4], "opaque"))
				return -EINVAL;
			flags |= VZ_RULE_OPAQUE;
		}
		return vz_spec_add(tok[2], tok[3], flags, lo, hi, dlo, dhi);
	}
	if (nt == 3 && !strcmp(tok[0], "whiteout"))
		return vz_spec_add(tok[2], NULL, VZ_RULE_WHITEOUT, lo, hi,
				   dlo, dhi);
	if (nt == 3 && !strcmp(tok[0], "virtual-dir"))
		return vz_spec_add(tok[2], NULL, VZ_RULE_VIRTUAL, lo, hi,
				   dlo, dhi);
	return -EINVAL;
}

static int vz_apply_config(char *buf)
{
	char *line = buf;
	int line_no = 0;

	while (line && *line) {
		char *tok[8], *p, *nl, *hash;
		int nt = 0, err;

		line_no++;
		nl = strchr(line, '\n');
		if (nl)
			*nl = '\0';
		for (hash = line; *hash; hash++) {
			if (*hash == '#' && (hash == line || hash[-1] == ' ' ||
					     hash[-1] == '\t' || hash[-1] == '\r')) {
				*hash = '\0';
				break;
			}
		}
		p = line;
		while (*p && nt < 8) {
			while (*p == ' ' || *p == '\t' || *p == '\r')
				p++;
			if (!*p)
				break;
			tok[nt++] = p;
			while (*p && *p != ' ' && *p != '\t' && *p != '\r')
				p++;
			if (*p)
				*p++ = '\0';
		}
		while (*p == ' ' || *p == '\t' || *p == '\r')
			p++;

		err = *p ? -EINVAL
			 : (nt ? vz_config_line(tok, nt) : 0);
		if (err) {
			pr_err("voidzmount: %s:%d: invalid configuration (%d)\n",
			       vz_config_path, line_no, err);
			return err;
		}
		line = nl ? nl + 1 : NULL;
	}
	return 0;
}

static int vz_read_config(const char *path, char **out)
{
	struct file *file;
	loff_t pos = 0;
	char *buf;
	ssize_t n;

	*out = NULL;
	if (!path || !*path)
		return -EINVAL;
	file = filp_open(path, O_RDONLY, 0);
	if (IS_ERR(file))
		return PTR_ERR(file);
	if (!S_ISREG(file_inode(file)->i_mode)) {
		fput(file);
		return -EINVAL;
	}
	if (i_size_read(file_inode(file)) > VZ_CONFIG_MAX) {
		fput(file);
		return -EFBIG;
	}
	buf = kmalloc(VZ_CONFIG_MAX + 1, GFP_KERNEL);
	if (!buf) {
		fput(file);
		return -ENOMEM;
	}
	for (n = 0; n < VZ_CONFIG_MAX; ) {
		ssize_t r = kernel_read(file, buf + n, VZ_CONFIG_MAX - n, &pos);

		if (r < 0) {
			fput(file);
			kfree(buf);
			return r;
		}
		if (r == 0)
			break;
		n += r;
	}
	fput(file);
	buf[n] = '\0';
	*out = buf;
	return 0;
}

static struct vz_node *vz_node_lookup(const char *path)
{
	struct vz_node *n;

	list_for_each_entry(n, &vz_nodes, all)
		if (!strcmp(n->path, path))
			return n;
	return NULL;
}

static struct vz_node *vz_node_get(const char *path)
{
	struct vz_node *n = vz_node_lookup(path);
	const char *slash;
	u32 hash;

	if (n)
		return n;
	n = kzalloc(sizeof(*n), GFP_KERNEL);
	if (!n)
		return ERR_PTR(-ENOMEM);
	n->path = kstrdup(path, GFP_KERNEL);
	if (!n->path) {
		kfree(n);
		return ERR_PTR(-ENOMEM);
	}
	slash = strrchr(path, '/');
	n->name_off = slash ? (u16)(slash - path + 1) : 0;
	n->name_len = strlen(path) - n->name_off;
	n->hash = full_name_hash(NULL, n->path + n->name_off, n->name_len);
	hash = full_name_hash(NULL, path, strlen(path));
	n->v_ino = hash ? hash : 1;
	INIT_LIST_HEAD(&n->all);
	INIT_LIST_HEAD(&n->sibling);
	INIT_LIST_HEAD(&n->children);
	INIT_LIST_HEAD(&n->rules);
	list_add_tail(&n->all, &vz_nodes);
	return n;
}

static bool vz_rule_overlap(const struct vz_rule *a, const struct vz_rule *b)
{
	const struct vz_rule *x = a, *y = b;
	u32 lo = max(a->uid_lo, b->uid_lo);
	u32 hi = min(a->uid_hi, b->uid_hi);

	if (lo > hi)
		return false;
	if (x->deny_lo > y->deny_lo)
		swap(x, y);
	if (x->deny_lo && x->deny_lo <= lo && lo <= x->deny_hi) {
		if (x->deny_hi >= hi)
			return false;
		lo = x->deny_hi + 1;
	}
	return !(y->deny_lo && y->deny_lo <= lo && y->deny_hi >= hi);
}

static int vz_rule_add(struct vz_node *node, const struct vz_spec *spec)
{
	struct vz_rule *rule, *pos;

	rule = kzalloc(sizeof(*rule), GFP_KERNEL);
	if (!rule)
		return -ENOMEM;
	rule->node = node;
	rule->uid_lo = spec->uid_lo;
	rule->uid_hi = spec->uid_hi;
	rule->deny_lo = spec->deny_lo;
	rule->deny_hi = spec->deny_hi;
	rule->flags = spec->flags;
	if (spec->rpath) {
		rule->src = kstrdup(spec->rpath, GFP_KERNEL);
		if (!rule->src) {
			kfree(rule);
			return -ENOMEM;
		}
		rule->flags |= VZ_RULE_DIR; /* refined after resolution */
	}

	if (!rule->uid_lo && !rule->uid_hi) {
		if (node->global) {
			struct vz_rule *old = node->global;

			kfree(old->src);
			old->src = rule->src;
			old->flags = rule->flags;
			kfree(rule);
			return 0;
		}
		node->global = rule;
		rule->flags |= VZ_RULE_DIR;
		return 0;
	}

	list_for_each_entry(pos, &node->rules, link) {
		if (pos->uid_lo == rule->uid_lo && pos->uid_hi == rule->uid_hi &&
		    pos->deny_lo == rule->deny_lo &&
		    pos->deny_hi == rule->deny_hi) {
			kfree(pos->src);
			pos->src = rule->src;
			pos->flags = rule->flags;
			kfree(rule);
			return 0;
		}
		if (vz_rule_overlap(pos, rule)) {
			kfree(rule->src);
			kfree(rule);
			return -EINVAL;
		}
	}

	list_for_each_entry(pos, &node->rules, link) {
		if (pos->uid_lo > rule->uid_lo)
			break;
	}
	list_add_tail(&rule->link, &pos->link);
	return 0;
}

static struct vz_anchor *vz_anchor_get(const char *path)
{
	struct vz_anchor *anchor;
	struct inode *inode;
	struct path p;

	if (kern_path(path, LOOKUP_FOLLOW, &p))
		return ERR_PTR(-ENOENT);
	inode = d_backing_inode(p.dentry);
	if (!inode || !S_ISDIR(inode->i_mode)) {
		path_put(&p);
		return ERR_PTR(-ENOTDIR);
	}

	list_for_each_entry(anchor, &vz_anchors, link) {
		if (anchor->inode == inode) {
			path_put(&p);
			return anchor;
		}
	}

	anchor = kzalloc(sizeof(*anchor), GFP_KERNEL);
	if (!anchor) {
		path_put(&p);
		return ERR_PTR(-ENOMEM);
	}
	INIT_LIST_HEAD(&anchor->link);
	INIT_LIST_HEAD(&anchor->children);
	anchor->path = p;
	anchor->inode = inode;
	list_add_tail(&anchor->link, &vz_anchors);
	return anchor;
}

static int vz_link_node(struct vz_node *node)
{
	struct vz_anchor *anchor;
	struct vz_node *parent;
	char *dir;
	char *slash;
	int ret = 0;

	dir = kstrdup(node->path, GFP_KERNEL);
	if (!dir)
		return -ENOMEM;
	slash = strrchr(dir, '/');
	if (slash == dir)
		dir[1] = '\0';
	else
		*slash = '\0';

	parent = vz_node_lookup(dir);
	if (parent) {
		node->parent = parent;
		list_add_tail(&node->sibling, &parent->children);
		goto out;
	}

	anchor = vz_anchor_get(dir);
	if (IS_ERR(anchor)) {
		ret = PTR_ERR(anchor);
		goto out;
	}
	node->anchor = anchor;
	list_add_tail(&node->sibling, &anchor->children);
out:
	kfree(dir);
	return ret;
}

static int vz_resolve_rule(struct vz_rule *rule)
{
	struct inode *inode;

	if (rule->flags & (VZ_RULE_WHITEOUT | VZ_RULE_VIRTUAL)) {
		rule->flags |= VZ_RULE_DIR;
		return 0;
	}
	if (!rule->src)
		return -EINVAL;
	if (kern_path(rule->src, LOOKUP_FOLLOW, &rule->target))
		return -ENOENT;
	inode = d_backing_inode(rule->target.dentry);
	if (!inode) {
		path_put(&rule->target);
		return -ENOENT;
	}
	if (vz_inode_is_proxy(inode)) {
		path_put(&rule->target);
		return -EINVAL;
	}
	rule->target_inode = inode;
	if (S_ISDIR(inode->i_mode))
		rule->flags |= VZ_RULE_DIR;
	else if (rule->flags & VZ_RULE_OPAQUE) {
		path_put(&rule->target);
		return -EINVAL;
	}
	kfree(rule->src);
	rule->src = NULL;
	return 0;
}

static int vz_build(void)
{
	struct vz_spec *spec, *spec_tmp;
	struct vz_node *node;
	struct vz_rule *rule;
	struct vz_anchor *anchor;
	int ret;

	list_for_each_entry(spec, &vz_specs, link) {
		node = vz_node_get(spec->vpath);
		if (IS_ERR(node))
			return PTR_ERR(node);
		ret = vz_rule_add(node, spec);
		if (ret)
			return ret;
	}
	list_for_each_entry_safe(spec, spec_tmp, &vz_specs, link) {
		list_del(&spec->link);
		kfree(spec->vpath);
		kfree(spec->rpath);
		kfree(spec);
	}

	list_for_each_entry(node, &vz_nodes, all) {
		if (!node->name_len)
			continue;
		ret = vz_link_node(node);
		if (ret)
			return ret;
	}

	list_for_each_entry(node, &vz_nodes, all) {
		list_for_each_entry(rule, &node->rules, link) {
			ret = vz_resolve_rule(rule);
			if (ret)
				return ret;
		}
		if (node->global) {
			ret = vz_resolve_rule(node->global);
			if (ret)
				return ret;
		}
	}

	list_for_each_entry(anchor, &vz_anchors, link) {
		ret = vz_sb_install(anchor->path.dentry->d_sb);
		if (ret)
			return ret;
		ret = vz_install_anchor(anchor);
		if (ret)
			return ret;
	}
	return 0;
}

static void vz_rule_free(struct vz_rule *rule)
{
	if (rule->target.dentry)
		path_put(&rule->target);
	kfree(rule->src);
	kfree(rule);
}

static void vz_specs_free(void)
{
	struct vz_spec *spec, *tmp;

	list_for_each_entry_safe(spec, tmp, &vz_specs, link) {
		list_del(&spec->link);
		kfree(spec->vpath);
		kfree(spec->rpath);
		kfree(spec);
	}
}

static void vz_teardown(void)
{
	struct vz_node *node, *node_tmp;
	struct vz_rule *rule, *rule_tmp;
	struct vz_anchor *anchor, *anchor_tmp;
	struct vz_sb *sb, *sb_tmp;

	vz_specs_free();

	list_for_each_entry(anchor, &vz_anchors, link)
		vz_uninstall_anchor(anchor);

	list_for_each_entry(sb, &vz_sbs, link) {
		if (sb->sb)
			shrink_dcache_sb(sb->sb);
	}
	synchronize_rcu();

	list_for_each_entry_safe(sb, sb_tmp, &vz_sbs, link) {
		vz_sb_restore(sb);
		kfree(sb->xattr);
		kfree(sb->fake_xattr);
		list_del(&sb->link);
		kfree(sb);
	}

	list_for_each_entry_safe(anchor, anchor_tmp, &vz_anchors, link) {
		list_del(&anchor->link);
		path_put(&anchor->path);
		kfree(anchor);
	}

	list_for_each_entry_safe(node, node_tmp, &vz_nodes, all) {
		list_for_each_entry_safe(rule, rule_tmp, &node->rules, link) {
			list_del(&rule->link);
			vz_rule_free(rule);
		}
		if (node->global)
			vz_rule_free(node->global);
		list_del(&node->all);
		kfree(node->path);
		kfree(node);
	}

	kfree(vz_bypass);
	vz_bypass = NULL;
	vz_bypass_count = 0;
}

static int __init voidzmount_init(void)
{
	char *buf = NULL;
	int ret;

	ret = vz_read_config(vz_config_path, &buf);
	if (ret == -ENOENT) {
		pr_info("voidzmount: no configuration at %s, starting empty\n",
			vz_config_path);
		return 0;
	}
	if (ret) {
		pr_err("voidzmount: cannot read %s (%d)\n", vz_config_path, ret);
		return ret;
	}

	ret = vz_apply_config(buf);
	kfree(buf);
	if (!ret)
		ret = vz_build();
	if (ret) {
		vz_teardown();
		return ret;
	}

	pr_info("voidzmount: configuration applied\n");
	return 0;
}

static void __exit voidzmount_exit(void)
{
	vz_teardown();
}

MODULE_LICENSE("GPL");
#ifdef VOIDZMOUNT_COMMIT_COUNT
MODULE_VERSION(VZ_VERSION " (" VOIDZMOUNT_COMMIT_COUNT ")");
#else
MODULE_VERSION(VZ_VERSION);
#endif
MODULE_AUTHOR("VoidZMount");
MODULE_DESCRIPTION("Mountless VFS path redirection engine");
module_param_named(config, vz_config_path, charp, 0400);
MODULE_PARM_DESC(config, "Rules file read once during module initialization");

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 13, 0)
MODULE_IMPORT_NS("VFS_internal_I_am_really_a_filesystem_and_am_NOT_a_driver");
MODULE_IMPORT_NS("ANDROID_GKI_VFS_EXPORT_ONLY");
#elif LINUX_VERSION_CODE >= KERNEL_VERSION(5, 0, 0)
MODULE_IMPORT_NS(VFS_internal_I_am_really_a_filesystem_and_am_NOT_a_driver);
MODULE_IMPORT_NS(ANDROID_GKI_VFS_EXPORT_ONLY);
#endif

fs_initcall(voidzmount_init);
module_exit(voidzmount_exit);

/* __VZ_PART6__ */
