/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Derived from NoMount userspace/src/nm.c and nm.h, Copyright (C) maxsteeel.
 * https://github.com/maxsteeel/nomount
 * Modified by ditzz/karr for VoidZMount, December 2026:
 * retain NoMount's partition walk and rule transport; remove the public CLI.
 * See ../../LICENSE for the GNU General Public License version 3.
 */
#include "helper.h"

/* NoMount path normalization: virtual paths are lexical, backing paths are not. */
static noinline int resolve_path(char *base, char *end, const char *cwd, const char *rel, int lexical) {
    if (!rel || !*rel || (*rel != '/' && (!cwd || *cwd != '/'))) return -EINVAL;
    if (base == end) return 0;
    char *out = base;
    for (int pass = (*rel == '/'); pass < 2; pass++) {
        for (const char *s = pass ? rel : cwd; *s; ) {
            while (*s == '/') s++;
            if (!*s) break;
            const char *c = s;
            while (*s && *s != '/') s++;
            size_t len = (size_t)(s - c);
            if (len > NAME_MAX) return -ENAMETOOLONG;
            if (lexical && c[0] == '.') {
                if (len == 1) continue;
                if (len == 2 && c[1] == '.') {
                    while (out > base && *--out != '/') {}
                    continue;
                }
            }
            if ((size_t)(end - out) <= len) return 0;
            *out++ = '/';
            memcpy(out, c, len);
            out += len;
        }
    }
    if (!lexical) {
        size_t rel_len = strlen(rel);
        if (rel_len && rel[rel_len - 1] == '/') {
            if (out == end) return 0;
            *out++ = '/';
        }
    }
    return out == base ? -EINVAL : (int)(out - base);
}

static noinline int nm_send_payload(struct nm_payload *payload) {
    payload->status = INT_MIN;
    unsigned long ptr = (unsigned long)payload;
    long ret = syscall(SYS_add_key, "voidzmount", "trigger", &ptr, sizeof(ptr), -1);
    return payload->status == INT_MIN ? (ret < 0 ? -errno : -EIO) : payload->status;
}

static const char *const nm_partitions[] = {
    "vendor", "system_ext", "product", "odm", "apex",
    "oem", "optics", "prism", "mi_ext", NULL,
};

static int nm_is_partition(const char *p, size_t len) {
    for (int i = 0; nm_partitions[i]; i++) {
        if (strlen(nm_partitions[i]) == len && !memcmp(p, nm_partitions[i], len)) return 1;
    }
    return len > 3 && !memcmp(p, "my_", 3);
}

static const char *nm_vpath(const struct nm_walk *ctx) {
    const char *path = ctx->path + ctx->root_len;
    if (!strncmp(path, "/system/", 8)) {
        const char *part = path + 8;
        size_t len = 0;
        while (part[len] && part[len] != '/') len++;
        if (nm_is_partition(part, len)) return path + 7;
    }
    return path;
}

static noinline int nm_path_join(char *dst, size_t dst_size, const char *a, const char *b) {
    size_t alen = strlen(a), blen = strlen(b);
    if (alen + 1 + blen + 1 > dst_size) return -ENAMETOOLONG;
    memcpy(dst, a, alen);
    dst[alen] = '/';
    memcpy(dst + alen + 1, b, blen);
    dst[alen + 1 + blen] = '\0';
    return 0;
}

static int nm_flush_rules(struct nm_payload *p) {
    if (!p->data_size) return 0;
    int error = nm_send_payload(p);
    p->arg1 = p->data_size = 0;
    return error;
}

/* NoMount's batching, restricted to global ADD_RULE records. */
static int nm_queue_rule(struct nm_payload *p, unsigned flags, const char *vpath, const char *rpath) {
    int error = 0;
    for (;;) {
        char *start = p->buffer + p->data_size, *end = p->buffer + sizeof(p->buffer);
        if ((size_t)(end - start) < sizeof(struct nm_rule_hdr)) goto full;
        char *v = start + sizeof(struct nm_rule_hdr);
        int vlen = resolve_path(v, end, NULL, vpath, 1), rlen = 0;
        if (vlen < 0) return vlen;
        if (!vlen) goto full;
        if (rpath && (rlen = resolve_path(v + vlen, end, NULL, rpath, 0)) <= 0) {
            if (rlen < 0) return rlen;
            goto full;
        }
        struct nm_rule_hdr *h = (void *)start;
        h->flags = flags;
        h->uid = h->uid_end = h->deny_start = h->deny_end = 0;
        h->v_len = (unsigned short)vlen;
        h->r_len = (unsigned short)rlen;
        p->data_size = (unsigned int)((v + vlen + rlen) - p->buffer);
        return error;
    full:
        if (!p->data_size) return -E2BIG;
        int rc = nm_flush_rules(p);
        if (!error) error = rc;
    }
}

static void nm_emit(struct nm_walk *ctx, unsigned flags) {
    const char *real = flags & NM_FLAG_WHITEOUT ? NULL : ctx->path;
    int rc = nm_queue_rule(ctx->payload, flags, nm_vpath(ctx), real);
    if (rc && !ctx->error) ctx->error = rc;
}

static DIR *nm_open_dir(int parent, const char *name) {
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return NULL;
    DIR *d = fdopendir(fd);
    if (!d) { int saved = errno; close(fd); errno = saved; }
    return d;
}

static int nm_dir_has_content(int parent, const char *name) {
    DIR *d = nm_open_dir(parent, name);
    if (!d) return -errno;
    int result = 0;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e) { if (errno) result = -errno; break; }
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (strcmp(e->d_name, ".replace") && strcmp(e->d_name, ".remove")) { result = 1; break; }
        unsigned char type = e->d_type;
        if (type == DT_UNKNOWN) {
            struct stat st;
            if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW)) { result = -errno; break; }
            type = st.st_mode >> 12;
        }
        if (type == DT_DIR && (result = nm_dir_has_content(dirfd(d), e->d_name))) break;
    }
    closedir(d);
    return result;
}

static int nm_dir_exists(const char *path) {
    struct stat st;
    if (stat(path, &st)) return errno == ENOENT || errno == ENOTDIR ? 0 : -errno;
    return S_ISDIR(st.st_mode);
}

static int nm_next_partition(const char **targets, char *part) {
    const char *p = *targets;
    while (*p == ' ') p++;
    size_t n = 0;
    while (p[n] && p[n] != ' ') n++;
    if (n >= PATH_MAX) return -ENAMETOOLONG;
    memcpy(part, p, n);
    part[n] = '\0';
    *targets = p + n;
    return n != 0;
}

static int nm_check_partition(const char *mod_path, const char *part_name) {
    char path[PATH_MAX];
    int rc = nm_path_join(path, sizeof(path), mod_path, part_name);
    if (rc) return rc;
    if ((rc = nm_dir_exists(path)) <= 0) return rc;
    if ((rc = nm_path_join(path, sizeof(path), "", part_name))) return rc;
    if ((rc = nm_dir_exists(path))) return rc;
    if ((rc = nm_path_join(path, sizeof(path), "/system", part_name))) return rc;
    return nm_dir_exists(path);
}

static int nm_marker(int fd, const char *name) {
    struct stat st;
    if (fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW)) return errno == ENOENT ? 0 : -errno;
    if (S_ISLNK(st.st_mode) && fstatat(fd, name, &st, 0))
        return errno == ENOENT || errno == ENOTDIR ? 1 : -errno;
    return !S_ISDIR(st.st_mode);
}

static int nm_directory_rule(int fd) {
    int rc = nm_marker(fd, ".remove");
    if (rc < 0) return rc;
    if (rc) return NM_FLAG_WHITEOUT;
    int opaque = nm_marker(fd, ".replace");
    if (opaque < 0) return opaque;
    if (!opaque) {
        char value;
        opaque = fgetxattr(fd, "trusted.overlay.opaque", &value, 1) == 1 && value == 'y';
    }
    if (!opaque) return 0;
    int entries = nm_dir_has_content(fd, ".");
    if (entries < 0) return entries;
    return entries ? NM_FLAG_OPAQUE : NM_FLAG_WHITEOUT;
}

static int nm_walk_module(struct nm_walk *ctx, int parent_fd, const char *name,
                          unsigned char type, const struct nm_ancestor *parent) {
    struct stat st;
    int rc = 0;
    if (type == DT_UNKNOWN) {
        if (fstatat(parent_fd, name, &st, AT_SYMLINK_NOFOLLOW)) return -errno;
        type = st.st_mode >> 12;
    }
    if (type == DT_LNK) {
        if (fstatat(parent_fd, name, &st, 0)) return errno == ENOENT || errno == ENOTDIR ? 0 : -errno;
        type = st.st_mode >> 12;
    }
    if (type != DT_DIR) {
        if (!strcmp(name, ".replace") || !strcmp(name, ".remove")) return 0;
        if (type == DT_CHR) nm_emit(ctx, NM_FLAG_WHITEOUT);
        else if (type == DT_REG) nm_emit(ctx, 0);
        return 0;
    }
    DIR *d = nm_open_dir(parent_fd, name);
    if (!d) return -errno;
    if (fstat(dirfd(d), &st)) { rc = -errno; goto done; }
    struct nm_ancestor here = { parent, st.st_dev, st.st_ino };
    for (const struct nm_ancestor *a = parent; a; a = a->parent)
        if (a->dev == here.dev && a->ino == here.ino) { rc = -ELOOP; goto done; }
    int flags = nm_directory_rule(dirfd(d));
    if (flags < 0) { rc = flags; goto done; }
    if (flags) nm_emit(ctx, flags);
    if (flags == NM_FLAG_WHITEOUT) goto done;
    size_t len = strlen(ctx->path);
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e) { if (errno) rc = -errno; break; }
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        rc = nm_path_join(ctx->path + len, sizeof(ctx->path) - len, "", e->d_name);
        if (rc) break;
        rc = nm_walk_module(ctx, dirfd(d), e->d_name, e->d_type, &here);
        ctx->path[len] = '\0';
        if (rc) break;
    }
done:
    closedir(d);
    return rc;
}

static int nm_walk_partitions(struct nm_walk *ctx) {
    const char *targets = NM_DEFAULT_TARGETS;
    char part[PATH_MAX];
    int rc;
    while ((rc = nm_next_partition(&targets, part)) > 0) {
        if ((rc = nm_check_partition(ctx->path, part)) < 0) return rc;
        if (!rc) continue;
        rc = nm_path_join(ctx->path + ctx->root_len, sizeof(ctx->path) - ctx->root_len, "", part);
        if (rc) return rc;
        rc = nm_walk_module(ctx, AT_FDCWD, ctx->path, DT_UNKNOWN, NULL);
        ctx->path[ctx->root_len] = '\0';
        if (rc) return rc;
    }
    return rc;
}

static int nm_inject(struct nm_payload *payload, const char *mod_path) {
    struct nm_walk ctx = { .payload = payload };
    int rc;
    if (!realpath(mod_path, ctx.path)) rc = -errno;
    else if ((rc = nm_dir_exists(ctx.path)) > 0) {
        ctx.root_len = strlen(ctx.path);
        payload->cmd = NM_CMD_ADD_RULE;
        rc = nm_walk_partitions(&ctx);
        if (!rc) rc = nm_flush_rules(payload);
        if (!rc) rc = ctx.error;
    } else if (!rc) rc = -ENOTDIR;
    if (rc) {
        static const char error[] = "vzm-helper: module injection failed\n";
        (void)write(STDERR_FILENO, error, sizeof(error) - 1);
    }
    return rc != 0;
}

/* Internal script interface only: no interactive rule/UID/catalog commands. */
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--try-lock")) {
        if (!flock(STDIN_FILENO, LOCK_EX | LOCK_NB)) return 0;
        return errno == EWOULDBLOCK ? 1 : 2;
    }
    struct nm_payload payload __attribute__((aligned(4096))) = { .magic = NOMOUNT_MAGIC_SIG };
    if (argc == 2 && !strcmp(argv[1], "--probe")) {
        payload.cmd = NM_CMD_GET_VERSION;
        return nm_send_payload(&payload) != 0;
    }
    if (argc == 3 && !strcmp(argv[1], "--inject") && argv[2][0] == '/')
        return nm_inject(&payload, argv[2]);
    return 2;
}
