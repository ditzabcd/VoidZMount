/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VoidZMount - mountless VFS redirection engine.
 *
 * This is an independent implementation written against the documented
 * Linux VFS interfaces. It is not derived from any other module's source.
 */

#ifndef _LINUX_VOIDZMOUNT_H
#define _LINUX_VOIDZMOUNT_H

#include <linux/version.h>
#include <linux/types.h>
#include <linux/fs.h>
#include <linux/dcache.h>
#include <linux/namei.h>
#include <linux/path.h>
#include <linux/file.h>
#include <linux/slab.h>
#include <linux/list.h>
#include <linux/hash.h>
#include <linux/string.h>
#include <linux/kstrtox.h>
#include <linux/cred.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/xattr.h>
#include <linux/exportfs.h>
#include <linux/magic.h>
#include <linux/compat.h>
#include <linux/rcupdate.h>

#include "vzm_compat.h"

#define VZ_VERSION "24"
#define VZ_CONFIG_MAX (64 * 1024)

#endif /* _LINUX_VOIDZMOUNT_H */
