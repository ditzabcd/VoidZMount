/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Derived from NoMount userspace/src/nm.h, Copyright (C) maxsteeel.
 * https://github.com/maxsteeel/nomount
 * Modified by ditzz/karr for VoidZMount: boot-only injection, probe and lock.
 * Public CLI, catalog, UID controls and unload commands removed, December 2026.
 * See ../../LICENSE for the GNU General Public License version 3.
 */
#ifndef VZM_HELPER_H
#define VZM_HELPER_H

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stddef.h>
#include <errno.h>
#include <sys/syscall.h>
#include <dirent.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <limits.h>
#include <sys/xattr.h>
#include <sys/file.h>

#define NOMOUNT_MAGIC_SIG 0x4E4F4D4F554E54ULL
#define noinline __attribute__((noinline))
/* Zig compiles the helper with -ffreestanding, where clang's limits.h omits
 * these POSIX limits. NoMount's original nm.h carried the same fallbacks. */
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef NAME_MAX
#define NAME_MAX 255
#endif
enum { NM_FLAG_WHITEOUT = 4, NM_FLAG_OPAQUE = 8 };
/* Preserve the existing kernel ABI command numbers. */
enum { NM_CMD_GET_VERSION = 1, NM_CMD_ADD_RULE = 2 };

struct nm_payload {
    unsigned long long magic;
    unsigned int cmd;
    unsigned int target_uid;
    int status;
    unsigned int arg1;
    unsigned int data_size;
    char buffer[4068];
} __attribute__((packed));

struct nm_rule_hdr {
    unsigned int flags;
    unsigned int uid;
    unsigned int uid_end;
    unsigned int deny_start;
    unsigned int deny_end;
    unsigned short v_len;
    unsigned short r_len;
} __attribute__((packed));

_Static_assert(sizeof(struct nm_payload) == 4096, "payload must occupy one page");

#define NM_DEFAULT_TARGETS \
    "system system_ext vendor odm product apex oem optics prism mi_ext " \
    "my_bigball my_carrier my_company my_engineering my_heytap my_manifest " \
    "my_preload my_product my_region my_reserve my_stock"

struct nm_walk {
    struct nm_payload *payload;
    size_t root_len;
    int error;
    char path[PATH_MAX];
};

struct nm_ancestor {
    const struct nm_ancestor *parent;
    dev_t dev;
    ino_t ino;
};

#endif
