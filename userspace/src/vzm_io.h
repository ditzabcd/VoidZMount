#ifndef VZM_IO_H
#define VZM_IO_H

#include "vzm_proto.h"
#include <string.h>

struct vzm_output {
    char *buf;
    size_t used;
    size_t cap;
    int fd;
};

static inline void vzm_write_all(int fd, const char *s, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, s + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        off += (size_t)n;
    }
}

#define vzm_print_strn(s, len) vzm_write_all(STDOUT_FILENO, (s), (len))
#define vzm_print_lit(s)       vzm_print_strn((s), sizeof(s) - 1)

static inline void vzm_out_flush(struct vzm_output *out) {
    if (out->used > 0) {
        vzm_write_all(out->fd, out->buf, out->used);
        out->used = 0;
    }
}

static inline void vzm_out_write(struct vzm_output *out, const char *s, size_t len) {
    while (len > 0) {
        if (out->used == out->cap) vzm_out_flush(out);
        size_t chunk = out->cap - out->used;
        if (chunk > len) chunk = len;
        memcpy(out->buf + out->used, s, chunk);
        out->used += chunk;
        s += chunk;
        len -= chunk;
    }
}

#define vzm_out_lit(out, s)          vzm_out_write((out), (s), sizeof(s) - 1)
#define vzm_out_lit_off(out, s, off) vzm_out_write((out), (s) + (off), (sizeof(s) - 1) - (size_t)(off))

static inline void vzm_out_str(struct vzm_output *out, const char *s) {
    vzm_out_write(out, s, strlen(s));
}

static inline void vzm_out_uint(struct vzm_output *out, unsigned int n) {
    char tmp[12];
    size_t i = sizeof(tmp);
    do {
        tmp[--i] = (char)('0' + (n % 10U));
        n /= 10U;
    } while (n > 0);
    vzm_out_write(out, tmp + i, sizeof(tmp) - i);
}

static inline void vzm_out_json_strn(struct vzm_output *out, const char *s, size_t len) {
    static const char hex[] = "0123456789abcdef";
    const char *seg = s;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 0x20 && c != '"' && c != '\\') continue;
        if (&s[i] > seg) vzm_out_write(out, seg, (size_t)(&s[i] - seg));
        if (c < 0x20) {
            char esc[6] = { '\\', 'u', '0', '0', hex[(c >> 4) & 0xF], hex[c & 0xF] };
            vzm_out_write(out, esc, sizeof(esc));
        } else {
            char esc[2] = { '\\', (char)c };
            vzm_out_write(out, esc, sizeof(esc));
        }
        seg = &s[i + 1];
    }
    if (&s[len] > seg) vzm_out_write(out, seg, (size_t)(&s[len] - seg));
}

static inline int vzm_parse_uid(const char *s, unsigned int *out) {
    if (!s || !*s) return -EINVAL;
    unsigned int uid = 0;
    for (; *s; s++) {
        unsigned int d = (unsigned int)(unsigned char)*s - '0';
        if (d > 9U || uid > (UINT_MAX - d) / 10U) return -EINVAL;
        uid = uid * 10U + d;
    }
    *out = uid;
    return 0;
}

static inline int vzm_parse_uid_range(const char *s, unsigned int *start, unsigned int *end) {
    if (!s || !*s) return -EINVAL;
    const char *dash = strchr(s, '-');
    size_t head = dash ? (size_t)(dash - s) : strlen(s);
    char buf[16];
    if (head == 0 || head >= sizeof(buf)) return -EINVAL;
    memcpy(buf, s, head);
    buf[head] = '\0';

    unsigned int first = 0, last = 0;
    if (vzm_parse_uid(buf, &first)) return -EINVAL;
    if (!dash || !dash[1]) {
        last = first;
    } else if (vzm_parse_uid(dash + 1, &last)) {
        return -EINVAL;
    }
    if (last < first) {
        unsigned int t = first;
        first = last;
        last = t;
    }
    *start = first;
    *end = last;
    return 0;
}

static inline int vzm_resolve_path(char *base, char *end, const char *cwd, const char *rel, int lexical) {
    if (!rel || !*rel || (*rel != '/' && (!cwd || *cwd != '/'))) return -EINVAL;
    if (base == end) return 0;

    char *out = base;
    for (int pass = (*rel == '/'); pass < 2; pass++) {
        const char *s = pass ? rel : cwd;
        while (*s) {
            while (*s == '/') s++;
            if (!*s) break;
            const char *seg = s;
            while (*s && *s != '/') s++;
            size_t len = (size_t)(s - seg);
            if (len > NAME_MAX) return -ENAMETOOLONG;
            if (lexical && seg[0] == '.') {
                if (len == 1) continue;
                if (len == 2 && seg[1] == '.') {
                    while (out > base && *--out != '/') {}
                    continue;
                }
            }
            if ((size_t)(end - out) <= len) return 0;
            *out++ = '/';
            memcpy(out, seg, len);
            out += len;
        }
    }
    if (!lexical) {
        size_t rlen = strlen(rel);
        if (rlen > 0 && rel[rlen - 1] == '/') {
            if (out == end) return 0;
            *out++ = '/';
        }
    }
    return out == base ? -EINVAL : (int)(out - base);
}

static inline int vzm_print_invalid_path(const char *path, int err) {
    vzm_print_lit("vzm: invalid path: ");
    vzm_print_strn(path, strlen(path));
    if (err == -ENAMETOOLONG) vzm_print_lit(" (name too long)\n");
    else vzm_print_lit("\n");
    return err;
}

static inline int vzm_print_errno(const char *what, int err) {
    char buf[256];
    struct vzm_output out = { buf, 0, sizeof(buf), STDERR_FILENO };
    vzm_out_lit(&out, "vzm: ");
    vzm_out_str(&out, what);
    vzm_out_lit(&out, ": errno ");
    vzm_out_uint(&out, (unsigned int)(err < 0 ? -err : err));
    vzm_out_lit(&out, "\n");
    vzm_out_flush(&out);
    return 1;
}

#endif /* VZM_IO_H */