#ifndef VZM_PROTO_H
#define VZM_PROTO_H

#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef NAME_MAX
#define NAME_MAX 255
#endif

#ifndef VZM_KEY_TYPE
#define VZM_KEY_TYPE "voidzmount"
#endif

#define VZM_MAGIC_SIG 0x564F49445A4D4E54ULL

enum {
    VZM_FLAG_VIRTUAL_DIR = 2,
    VZM_FLAG_WHITEOUT    = 4,
    VZM_FLAG_OPAQUE      = 8,
};

enum {
    VZM_CMD_UNSPEC = 0,
    VZM_CMD_GET_VERSION,
    VZM_CMD_ADD_RULE,
    VZM_CMD_DEL_RULE,
    VZM_CMD_ADD_UID,
    VZM_CMD_DEL_UID,
    VZM_CMD_CLEAR_ALL,
    VZM_CMD_CLEAR_RULES,
    VZM_CMD_CLEAR_UIDS,
    VZM_CMD_GET_LIST,
    VZM_CMD_GET_UIDS,
    VZM_CMD_BLOCK_ISOLATED_UIDS,
    VZM_CMD_GET_ISOLATED_STATE,
};

struct vzm_payload {
    unsigned long long magic;
    unsigned int cmd;
    unsigned int target_uid;
    int status;
    unsigned int arg1;
    unsigned int data_size;
    char buffer[4068];
} __attribute__((packed));

struct vzm_workspace {
    struct vzm_payload payload;
    char cwd[PATH_MAX];
} __attribute__((aligned(4096)));

struct vzm_rule_hdr {
    unsigned int flags;
    unsigned int uid;
    unsigned int uid_end;
    unsigned int deny_start;
    unsigned int deny_end;
    unsigned short v_len;
    unsigned short r_len;
} __attribute__((packed));

struct vzm_del_hdr {
    unsigned int uid;
    unsigned int uid_end;
    unsigned int deny_start;
    unsigned int deny_end;
    unsigned short v_len;
} __attribute__((packed));

_Static_assert(sizeof(struct vzm_payload) == 4096, "payload must occupy exactly one 4KB page");
_Static_assert(__builtin_offsetof(struct vzm_workspace, payload) == 0, "payload must align to page boundary");
_Static_assert(sizeof(struct vzm_rule_hdr) == 24, "vzm_rule_hdr ABI size mismatch");
_Static_assert(sizeof(struct vzm_del_hdr) == 18, "vzm_del_hdr ABI size mismatch");

static inline int vzm_send_payload(struct vzm_payload *payload) {
    payload->status = INT_MIN;
    unsigned long ptr = (unsigned long)payload;
    long ret = syscall(SYS_add_key, VZM_KEY_TYPE, "trigger", &ptr, sizeof(ptr), -1);
    if (payload->status == INT_MIN) {
        return ret < 0 ? -errno : -EIO;
    }
    return payload->status;
}

#endif /* VZM_PROTO_H */