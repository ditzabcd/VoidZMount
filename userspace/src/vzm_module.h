#ifndef VZM_MODULE_H
#define VZM_MODULE_H

#include "vzm_io.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/xattr.h>

enum vzm_cli_action {
    ACTION_NONE = 0,
    ACTION_RULE_ADD,
    ACTION_RULE_DEL,
    ACTION_RULE_LIST,
    ACTION_RULE_CLEAR,
    ACTION_UID_ADD,
    ACTION_UID_DEL,
    ACTION_UID_LIST,
    ACTION_UID_CLEAR,
    ACTION_CLEAR_ALL,
    ACTION_VERSION,
    ACTION_BLOCK_ISOLATED_UIDS,
    ACTION_MODULE_LOAD,
    ACTION_MODULE_UNLOAD,
    ACTION_MODULE_LIST,
};

struct vzm_args {
    enum vzm_cli_action action;
    int data_start_idx;
    int is_json;
    int is_whiteout;
    int is_opaque;
    unsigned int target_uid;
    unsigned int target_uid_end;
    unsigned int deny_start;
    unsigned int deny_end;
    const char *mod_path;
    const char *mod_targets;
    const char *mod_only;
};

#define VZM_DEFAULT_TARGETS \
    "system system_ext vendor odm product apex oem optics prism mi_ext " \
    "my_bigball my_carrier my_company my_engineering my_heytap my_manifest " \
    "my_preload my_product my_region my_reserve my_stock"

struct vzm_part_spec {
    const char *name;
    size_t len;
};

static const struct vzm_part_spec vzm_known_partitions[] = {
    { "vendor",     6 },
    { "system_ext", 10 },
    { "product",    7 },
    { "odm",        3 },
    { "apex",       4 },
    { "oem",        3 },
    { "optics",     6 },
    { "prism",      5 },
    { "mi_ext",     6 },
};

struct vzm_modinfo {
    char *mod_id;
    char *name;
    char *root;
    size_t mod_id_len;
    size_t name_len;
    size_t root_len;
    int disable;
    int skip;
    int has_injectable;
    unsigned int count;
    int first_map;
    int nmaps;
};

struct vzm_mapping {
    char *vpath;
    char *real;
    size_t vpath_len;
    size_t real_len;
    int dir;
};

struct vzm_catalog {
    struct vzm_modinfo *mods;
    int nmods;
    int mods_cap;
    struct vzm_mapping *maps;
    int nmaps;
    int maps_cap;
};

struct vzm_walk {
    struct vzm_payload *payload;
    struct vzm_catalog *catalog;
    int module_index;
    size_t root_len;
    int has_injectable;
    int error;
    char path[PATH_MAX];
};

struct vzm_ancestor {
    const struct vzm_ancestor *parent;
    dev_t dev;
    ino_t ino;
};

static inline char *vzm_strndup_heap(const char *s, size_t len) {
    char *p = (char *)malloc(len + 1);
    if (p) {
        memcpy(p, s, len);
        p[len] = '\0';
    }
    return p;
}

static inline int vzm_catalog_add_module(struct vzm_catalog *cat, const char *mod_id, size_t id_len,
                                         const char *name, size_t name_len,
                                         const char *root, size_t root_len,
                                         int disable, int skip) {
    if (cat->nmods >= cat->mods_cap) {
        int cap = cat->mods_cap ? cat->mods_cap * 2 : 16;
        struct vzm_modinfo *m = (struct vzm_modinfo *)realloc(cat->mods, (size_t)cap * sizeof(*m));
        if (!m) return -ENOMEM;
        cat->mods = m;
        cat->mods_cap = cap;
    }
    struct vzm_modinfo *m = &cat->mods[cat->nmods];
    memset(m, 0, sizeof(*m));
    m->mod_id = vzm_strndup_heap(mod_id, id_len);
    m->name = vzm_strndup_heap(name, name_len);
    m->root = vzm_strndup_heap(root, root_len);
    if (!m->mod_id || !m->name || !m->root) {
        free(m->mod_id);
        free(m->name);
        free(m->root);
        return -ENOMEM;
    }
    m->mod_id_len = id_len;
    m->name_len = name_len;
    m->root_len = root_len;
    m->disable = disable;
    m->skip = skip;
    m->first_map = cat->nmaps;
    return cat->nmods++;
}

static inline int vzm_catalog_add_mapping(struct vzm_catalog *cat, int module,
                                          const char *vpath, const char *real, int dir) {
    if (cat->nmaps >= cat->maps_cap) {
        int cap = cat->maps_cap ? cat->maps_cap * 2 : 32;
        struct vzm_mapping *m = (struct vzm_mapping *)realloc(cat->maps, (size_t)cap * sizeof(*m));
        if (!m) return -ENOMEM;
        cat->maps = m;
        cat->maps_cap = cap;
    }
    size_t vlen = strlen(vpath);
    size_t rlen = strlen(real);
    struct vzm_mapping *m = &cat->maps[cat->nmaps];
    m->vpath = vzm_strndup_heap(vpath, vlen);
    m->real = vzm_strndup_heap(real, rlen);
    if (!m->vpath || !m->real) {
        free(m->vpath);
        free(m->real);
        return -ENOMEM;
    }
    m->vpath_len = vlen;
    m->real_len = rlen;
    m->dir = dir;
    cat->nmaps++;
    cat->mods[module].nmaps++;
    return 0;
}

static inline void vzm_catalog_free(struct vzm_catalog *cat) {
    for (int i = 0; i < cat->nmods; i++) {
        free(cat->mods[i].mod_id);
        free(cat->mods[i].name);
        free(cat->mods[i].root);
    }
    for (int i = 0; i < cat->nmaps; i++) {
        free(cat->maps[i].vpath);
        free(cat->maps[i].real);
    }
    free(cat->mods);
    free(cat->maps);
}

static inline int vzm_path_prefix(const char *path, size_t len, const char *prefix, size_t n) {
    return n <= len && (n == len || path[n] == '/') && memcmp(path, prefix, n) == 0;
}

static inline void vzm_catalog_count(struct vzm_catalog *cat, const char *virt, size_t vlen,
                                     const char *real, size_t rlen) {
    for (int i = 0; i < cat->nmods; i++) {
        struct vzm_modinfo *m = &cat->mods[i];
        if (vzm_path_prefix(real, rlen, m->root, m->root_len)) {
            m->count++;
            continue;
        }
        for (int k = 0; k < m->nmaps; k++) {
            const struct vzm_mapping *mp = &cat->maps[m->first_map + k];
            size_t vl = mp->vpath_len;
            if ((!mp->dir && vlen != vl) || !vzm_path_prefix(virt, vlen, mp->vpath, vl)) continue;
            size_t suffix = vlen - vl;
            size_t rl = mp->real_len;
            if (suffix > 0 && rl > 0 && mp->real[rl - 1] == '/') rl--;
            if (rlen != rl + suffix) continue;
            if (memcmp(real, mp->real, rl) != 0 || memcmp(real + rl, virt + vl, suffix) != 0) continue;
            m->count++;
            break;
        }
    }
}

static inline int vzm_is_partition(const char *p, size_t len) {
    for (size_t i = 0; i < sizeof(vzm_known_partitions) / sizeof(vzm_known_partitions[0]); i++) {
        if (vzm_known_partitions[i].len == len && memcmp(p, vzm_known_partitions[i].name, len) == 0) {
            return 1;
        }
    }
    return len > 3 && memcmp(p, "my_", 3) == 0;
}

static inline const char *vzm_vpath(const struct vzm_walk *ctx) {
    const char *path = ctx->path + ctx->root_len;
    if (strncmp(path, "/system/", 8) == 0) {
        const char *part = path + 8;
        size_t len = 0;
        while (part[len] && part[len] != '/') len++;
        if (vzm_is_partition(part, len)) return path + 7;
    }
    return path;
}

static inline int vzm_flush_rules(struct vzm_payload *p) {
    if (!p->data_size) return 0;
    int err = vzm_send_payload(p);
    p->arg1 = 0;
    p->data_size = 0;
    return err;
}

static inline int vzm_queue_rule(struct vzm_payload *p, const struct vzm_args *args, unsigned int flags,
                                 const char *cwd, const char *vpath, const char *rpath) {
    int err = 0;
    size_t hdr_sz = (p->cmd == VZM_CMD_ADD_RULE) ? sizeof(struct vzm_rule_hdr) : sizeof(struct vzm_del_hdr);
    for (;;) {
        char *start = p->buffer + p->data_size;
        char *end = p->buffer + sizeof(p->buffer);
        if ((size_t)(end - start) < hdr_sz) goto flush_page;

        char *v = start + hdr_sz;
        int vlen = vzm_resolve_path(v, end, cwd, vpath, 1);
        int rlen = 0;
        if (vlen < 0) return vzm_print_invalid_path(vpath, vlen);
        if (vlen == 0) goto flush_page;

        if (rpath) {
            rlen = vzm_resolve_path(v + vlen, end, cwd, rpath, 0);
            if (rlen < 0) return vzm_print_invalid_path(rpath, rlen);
            if (rlen <= 0) goto flush_page;
        }

        if (p->cmd == VZM_CMD_ADD_RULE) {
            struct vzm_rule_hdr h = {
                .flags = flags,
                .uid = args->target_uid,
                .uid_end = args->target_uid_end,
                .deny_start = args->deny_start,
                .deny_end = args->deny_end,
                .v_len = (unsigned short)vlen,
                .r_len = (unsigned short)rlen,
            };
            memcpy(start, &h, sizeof(h));
        } else {
            struct vzm_del_hdr h = {
                .uid = args->target_uid,
                .uid_end = args->target_uid_end,
                .deny_start = args->deny_start,
                .deny_end = args->deny_end,
                .v_len = (unsigned short)vlen,
            };
            memcpy(start, &h, sizeof(h));
        }
        p->data_size = (unsigned int)((v + vlen + rlen) - p->buffer);
        return err;

    flush_page:
        if (!p->data_size) return -E2BIG;
        int rc = vzm_flush_rules(p);
        if (!err) err = rc;
    }
}

static inline DIR *vzm_open_dir_at(int parent_fd, const char *name) {
    int fd = openat(parent_fd, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return NULL;
    DIR *d = fdopendir(fd);
    if (!d) {
        int saved = errno;
        close(fd);
        errno = saved;
    }
    return d;
}

static inline int vzm_dir_has_content(int parent_fd, const char *name) {
    DIR *d = vzm_open_dir_at(parent_fd, name);
    if (!d) return -errno;
    int dfd = dirfd(d);
    int result = 0;
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e) {
            if (errno) result = -errno;
            break;
        }
        if (e->d_name[0] == '.') {
            if (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2])) continue;
            if (strcmp(e->d_name, ".replace") == 0 || strcmp(e->d_name, ".remove") == 0) {
                unsigned char type = e->d_type;
                if (type == DT_UNKNOWN) {
                    struct stat st;
                    if (fstatat(dfd, e->d_name, &st, AT_SYMLINK_NOFOLLOW)) {
                        result = -errno;
                        break;
                    }
                    type = (unsigned char)(st.st_mode >> 12);
                }
                if (type == DT_DIR) {
                    result = vzm_dir_has_content(dfd, e->d_name);
                    if (result != 0) break;
                }
                continue;
            }
        }
        result = 1;
        break;
    }
    closedir(d);
    return result;
}

static inline int vzm_marker_at(int dir_fd, const char *name) {
    struct stat st;
    if (fstatat(dir_fd, name, &st, AT_SYMLINK_NOFOLLOW)) {
        return errno == ENOENT ? 0 : -errno;
    }
    if (S_ISLNK(st.st_mode) && fstatat(dir_fd, name, &st, 0)) {
        return (errno == ENOENT || errno == ENOTDIR) ? 1 : -errno;
    }
    return !S_ISDIR(st.st_mode);
}

static inline int vzm_directory_rule(int dir_fd, int check_contents) {
    int rc = vzm_marker_at(dir_fd, ".remove");
    if (rc < 0) return rc;
    if (rc) return VZM_FLAG_WHITEOUT;

    int opaque = vzm_marker_at(dir_fd, ".replace");
    if (opaque < 0) return opaque;
    if (!opaque) {
        char val = 0;
        opaque = (fgetxattr(dir_fd, "trusted.overlay.opaque", &val, 1) == 1 && val == 'y');
    }
    if (!opaque) return 0;
    if (!check_contents) return VZM_FLAG_OPAQUE;

    int entries = vzm_dir_has_content(dir_fd, ".");
    if (entries < 0) return entries;
    return entries ? VZM_FLAG_OPAQUE : VZM_FLAG_WHITEOUT;
}

static inline int vzm_collect_mapping(struct vzm_walk *ctx, unsigned int flags) {
    char target[PATH_MAX];
    target[0] = '\0';
    if (!(flags & VZM_FLAG_WHITEOUT) && !realpath(ctx->path, target)) return -errno;
    return vzm_catalog_add_mapping(ctx->catalog, ctx->module_index, vzm_vpath(ctx), target,
                                   (flags & VZM_FLAG_VIRTUAL_DIR) ? 1 : 0);
}

static inline void vzm_emit(struct vzm_walk *ctx, unsigned int flags) {
    static const struct vzm_args global_rule = { 0 };
    int rc = 0;
    if (ctx->catalog) {
        if (!(flags & VZM_FLAG_WHITEOUT)) return;
        rc = vzm_collect_mapping(ctx, flags);
    } else {
        unsigned int cmd = ctx->payload->cmd;
        const char *real;

        if (cmd != VZM_CMD_ADD_RULE && cmd != VZM_CMD_DEL_RULE)
            return;
        real = (cmd == VZM_CMD_ADD_RULE && !(flags & VZM_FLAG_WHITEOUT)) ? ctx->path : NULL;
        rc = vzm_queue_rule(ctx->payload, &global_rule, flags, NULL, vzm_vpath(ctx), real);
    }
    if (rc && !ctx->error) ctx->error = rc;
}

static int vzm_walk_module(struct vzm_walk *ctx, size_t path_len, int parent_fd, const char *name,
                           unsigned char type, const struct vzm_ancestor *parent) {
    struct stat st;
    int rc = 0;

    if (type == DT_UNKNOWN) {
        if (fstatat(parent_fd, name, &st, AT_SYMLINK_NOFOLLOW)) return -errno;
        type = (unsigned char)(st.st_mode >> 12);
    }
    if (type == DT_LNK) {
        if (fstatat(parent_fd, name, &st, 0)) {
            return (errno == ENOENT || errno == ENOTDIR) ? 0 : -errno;
        }
        type = (unsigned char)(st.st_mode >> 12);
        if (ctx->catalog) {
            rc = vzm_collect_mapping(ctx, type == DT_DIR ? VZM_FLAG_VIRTUAL_DIR : 0);
            if (rc) return rc;
        }
    }
    if (type != DT_DIR) {
        if (name[0] == '.' && (strcmp(name, ".replace") == 0 || strcmp(name, ".remove") == 0)) return 0;
        if (type == DT_CHR) vzm_emit(ctx, VZM_FLAG_WHITEOUT);
        else if (type == DT_REG && !ctx->catalog) vzm_emit(ctx, 0);
        return 0;
    }

    DIR *d = vzm_open_dir_at(parent_fd, name);
    if (!d) return -errno;
    int dfd = dirfd(d);

    if (fstat(dfd, &st)) {
        rc = -errno;
        goto done;
    }

    struct vzm_ancestor here = { parent, st.st_dev, st.st_ino };
    for (const struct vzm_ancestor *a = parent; a; a = a->parent) {
        if (a->dev == here.dev && a->ino == here.ino) {
            rc = -ELOOP;
            goto done;
        }
    }

    unsigned int cmd = ctx->payload ? ctx->payload->cmd : VZM_CMD_UNSPEC;
    int flags = vzm_directory_rule(dfd, cmd != VZM_CMD_DEL_RULE);
    if (flags < 0) {
        rc = flags;
        goto done;
    }
    if (flags) vzm_emit(ctx, (unsigned int)flags);
    if (flags == VZM_FLAG_WHITEOUT && cmd != VZM_CMD_DEL_RULE) goto done;

    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e) {
            if (errno) rc = -errno;
            break;
        }
        if (e->d_name[0] == '.' && (!e->d_name[1] || (e->d_name[1] == '.' && !e->d_name[2]))) continue;
        if (e->d_type == DT_REG && ctx->catalog) continue;

        size_t nlen = strlen(e->d_name);
        if (path_len + 1 + nlen + 1 > sizeof(ctx->path)) {
            rc = -ENAMETOOLONG;
            break;
        }
        ctx->path[path_len] = '/';
        memcpy(ctx->path + path_len + 1, e->d_name, nlen + 1);

        rc = vzm_walk_module(ctx, path_len + 1 + nlen, dfd, e->d_name, e->d_type, &here);
        ctx->path[path_len] = '\0';
        if (rc) break;
    }

done:
    closedir(d);
    return rc;
}

static inline int vzm_dir_exists_abs(const char *path) {
    struct stat st;
    if (stat(path, &st)) return (errno == ENOENT || errno == ENOTDIR) ? 0 : -errno;
    return S_ISDIR(st.st_mode);
}

static inline int vzm_check_partition_at(int mod_fd, const char *part, size_t plen) {
    struct stat st;
    if (fstatat(mod_fd, part, &st, 0)) {
        return (errno == ENOENT || errno == ENOTDIR) ? 0 : -errno;
    }
    if (!S_ISDIR(st.st_mode)) return 0;

    char sys_target[NAME_MAX + 16];
    if (plen + 9 >= sizeof(sys_target)) return -ENAMETOOLONG;

    sys_target[0] = '/';
    memcpy(sys_target + 1, part, plen + 1);
    int rc = vzm_dir_exists_abs(sys_target);
    if (rc != 0) return rc;

    memcpy(sys_target, "/system/", 8);
    memcpy(sys_target + 8, part, plen + 1);
    return vzm_dir_exists_abs(sys_target);
}

static inline int vzm_walk_partitions(struct vzm_walk *ctx, int mod_fd, const char *targets) {
    char part[NAME_MAX + 1];
    const char *p = targets;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        size_t plen = 0;
        while (p[plen] && p[plen] != ' ') plen++;
        if (plen > NAME_MAX) return -ENAMETOOLONG;
        memcpy(part, p, plen);
        part[plen] = '\0';
        p += plen;

        int rc = vzm_check_partition_at(mod_fd, part, plen);
        if (rc < 0) return rc;
        if (!rc) continue;

        ctx->has_injectable = 1;
        if (!ctx->payload && !ctx->catalog) continue;

        if (ctx->root_len + 1 + plen + 1 > sizeof(ctx->path)) return -ENAMETOOLONG;
        ctx->path[ctx->root_len] = '/';
        memcpy(ctx->path + ctx->root_len + 1, part, plen + 1);

        rc = vzm_walk_module(ctx, ctx->root_len + 1 + plen, mod_fd, part, DT_DIR, NULL);
        ctx->path[ctx->root_len] = '\0';
        if (rc) return rc;
    }
    return 0;
}

static inline int vzm_mod_in_list(const char *mod_id, size_t id_len, const char *list) {
    const char *p = list;
    while (*p) {
        const char *comma = strchr(p, ',');
        size_t plen = comma ? (size_t)(comma - p) : strlen(p);
        if (plen == id_len && memcmp(p, mod_id, id_len) == 0) return 1;
        if (!comma) break;
        p = comma + 1;
    }
    return 0;
}

static inline int vzm_read_module_name_at(int mod_fd, char *name_out, size_t name_size) {
    name_out[0] = '\0';
    int fd = openat(mod_fd, "module.prop", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -errno;

    char buf[2048];
    size_t used = 0;
    int err = 0;
    while (used < sizeof(buf) - 1) {
        ssize_t n = read(fd, buf + used, sizeof(buf) - 1 - used);
        if (n < 0) {
            if (errno == EINTR) continue;
            err = -errno;
            break;
        }
        if (n == 0) break;
        used += (size_t)n;
    }
    close(fd);
    if (err) return err;
    buf[used] = '\0';

    const char *p = buf;
    while (*p) {
        if (strncmp(p, "name=", 5) == 0) {
            size_t len = 0;
            while (p[5 + len] && p[5 + len] != '\r' && p[5 + len] != '\n') len++;
            if (len >= name_size) len = name_size - 1;
            memcpy(name_out, p + 5, len);
            name_out[len] = '\0';
            return 0;
        }
        p = strchr(p, '\n');
        if (!p) break;
        p++;
    }
    return 0;
}

static inline int vzm_cmd_module_load_or_unload(struct vzm_workspace *ws, const struct vzm_args *args, int is_load) {
    struct vzm_walk ctx = { .payload = &ws->payload };
    int rc = 0;
    int mod_fd = -1;

    if (!args->mod_path) {
        rc = -EINVAL;
    } else if (!realpath(args->mod_path, ctx.path)) {
        rc = -errno;
    } else {
        mod_fd = open(ctx.path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (mod_fd < 0) {
            rc = (errno == ENOTDIR) ? -ENOTDIR : -errno;
        } else {
            ctx.root_len = strlen(ctx.path);
            ctx.payload->cmd = is_load ? VZM_CMD_ADD_RULE : VZM_CMD_DEL_RULE;
            ctx.payload->arg1 = 0;
            ctx.payload->data_size = 0;
            rc = vzm_walk_partitions(&ctx, mod_fd, args->mod_targets ? args->mod_targets : VZM_DEFAULT_TARGETS);
            close(mod_fd);
            if (!rc) rc = vzm_flush_rules(ctx.payload);
            if (!rc) rc = ctx.error;
        }
    }

    if (rc) vzm_print_errno(is_load ? "module load" : "module unload", rc);
    const char *status = is_load ? "vzm_load_status=" : "vzm_unload_status=";
    vzm_write_all(STDERR_FILENO, status, strlen(status));
    vzm_write_all(STDERR_FILENO, rc ? "1\n" : "0\n", 2);
    return rc != 0;
}

static inline int vzm_cmd_module_list(struct vzm_workspace *ws, const struct vzm_args *args) {
    static const char modules_dir[] = "/data/adb/modules";
    DIR *d = opendir(modules_dir);
    if (!d) return vzm_print_errno("module list", -errno);
    int root_fd = dirfd(d);

    char base_real[PATH_MAX];
    if (!realpath(modules_dir, base_real)) {
        int err = -errno;
        closedir(d);
        return vzm_print_errno("module list", err);
    }
    size_t base_real_len = strlen(base_real);

    struct vzm_output out = { ws->cwd, 0, sizeof(ws->cwd), STDOUT_FILENO };
    struct vzm_catalog cat = { 0 };
    const char *targets = args->mod_targets ? args->mod_targets : VZM_DEFAULT_TARGETS;

    ws->payload.cmd = VZM_CMD_GET_LIST;
    ws->payload.arg1 = 0;
    int rc = vzm_send_payload(&ws->payload);

    while (!rc) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e) {
            if (errno) rc = -errno;
            break;
        }
        const char *mod_id = e->d_name;
        if (mod_id[0] == '.') continue;
        size_t id_len = strlen(mod_id);
        if (id_len == 10 && memcmp(mod_id, "voidzmount", 10) == 0) continue;
        if (args->mod_only && !vzm_mod_in_list(mod_id, id_len, args->mod_only)) continue;

        struct stat lst;
        if (fstatat(root_fd, mod_id, &lst, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT || errno == ENOTDIR) continue;
            rc = -errno;
            break;
        }

        int mod_fd = openat(root_fd, mod_id, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (mod_fd < 0) {
            if (errno == ENOENT || errno == ENOTDIR) continue;
            rc = -errno;
            break;
        }

        char name[256];
        rc = vzm_read_module_name_at(mod_fd, name, sizeof(name));
        if (rc == -ENOENT) {
            close(mod_fd);
            rc = 0;
            continue;
        }
        if (rc) {
            close(mod_fd);
            break;
        }

        struct vzm_walk ctx = { .catalog = &cat };
        if (S_ISLNK(lst.st_mode)) {
            char link_path[PATH_MAX];
            if ((sizeof(modules_dir) - 1) + 1 + id_len + 1 > sizeof(link_path)) {
                close(mod_fd);
                rc = -ENAMETOOLONG;
                break;
            }
            memcpy(link_path, modules_dir, sizeof(modules_dir) - 1);
            link_path[sizeof(modules_dir) - 1] = '/';
            memcpy(link_path + sizeof(modules_dir), mod_id, id_len + 1);
            if (!realpath(link_path, ctx.path)) {
                close(mod_fd);
                rc = -errno;
                break;
            }
            ctx.root_len = strlen(ctx.path);
        } else {
            if (base_real_len + 1 + id_len + 1 > sizeof(ctx.path)) {
                close(mod_fd);
                rc = -ENAMETOOLONG;
                break;
            }
            memcpy(ctx.path, base_real, base_real_len);
            ctx.path[base_real_len] = '/';
            memcpy(ctx.path + base_real_len + 1, mod_id, id_len + 1);
            ctx.root_len = base_real_len + 1 + id_len;
        }

        int disable = (faccessat(mod_fd, "disable", F_OK, 0) == 0);
        if (!disable && errno != ENOENT && errno != ENOTDIR) {
            close(mod_fd);
            rc = -errno;
            break;
        }
        int skip = (faccessat(mod_fd, "skip_mount", F_OK, 0) == 0);
        if (!skip && errno != ENOENT && errno != ENOTDIR) {
            close(mod_fd);
            rc = -errno;
            break;
        }

        int index = vzm_catalog_add_module(&cat, mod_id, id_len, name, strlen(name),
                                           ctx.path, ctx.root_len, disable, skip);
        if (index < 0) {
            close(mod_fd);
            rc = -ENOMEM;
            break;
        }
        ctx.module_index = index;
        rc = vzm_walk_partitions(&ctx, mod_fd, targets);
        close(mod_fd);
        if (!rc) rc = ctx.error;
        cat.mods[index].has_injectable = ctx.has_injectable;
        if (rc) break;
    }
    closedir(d);

    while (!rc && ws->payload.data_size > 0) {
        const char *data = ws->payload.buffer;
        size_t pos = 0;
        size_t total = ws->payload.data_size;
        while (pos + sizeof(struct vzm_rule_hdr) <= total) {
            struct vzm_rule_hdr h;
            memcpy(&h, data + pos, sizeof(h));
            pos += sizeof(h);
            if (pos + h.v_len + h.r_len > total) break;
            const char *v = data + pos;
            pos += h.v_len;
            const char *r = data + pos;
            pos += h.r_len;
            if (h.v_len >= PATH_MAX || h.r_len >= PATH_MAX) continue;
            vzm_catalog_count(&cat, v, h.v_len, r, h.r_len);
        }
        if (ws->payload.arg1 == ~0U) break;
        rc = vzm_send_payload(&ws->payload);
    }

    if (!rc) {
        vzm_out_lit(&out, "{\n  \"mods\": [");
        for (int i = 0; i < cat.nmods; i++) {
            const struct vzm_modinfo *m = &cat.mods[i];
            if (i > 0) vzm_out_lit(&out, ",");
            vzm_out_lit(&out, "\n    {\"modId\": \"");
            vzm_out_json_strn(&out, m->mod_id, m->mod_id_len);
            vzm_out_lit(&out, "\", \"realName\": \"");
            vzm_out_json_strn(&out, m->name, m->name_len);
            vzm_out_str(&out, m->disable ? "\", \"disable\": true" : "\", \"disable\": false");
            vzm_out_str(&out, m->skip ? ", \"skipMount\": true" : ", \"skipMount\": false");
            vzm_out_str(&out, m->has_injectable ? ", \"hasInjectable\": true, " : ", \"hasInjectable\": false, ");
            vzm_out_lit(&out, "\"fileCount\": ");
            vzm_out_uint(&out, m->count);
            vzm_out_lit(&out, "}");
        }
        vzm_out_lit(&out, "\n  ]\n}\n");
        vzm_out_flush(&out);
    }

    vzm_catalog_free(&cat);
    return rc ? vzm_print_errno("module list", rc) : 0;
}

#endif /* VZM_MODULE_H */