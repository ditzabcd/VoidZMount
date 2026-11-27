/*
 * vzm.c - VoidZMount CLI Userspace Tool
 */
#include "vzm.h"
#include <sys/file.h>

static void vzm_parse_cli(int argc, char **argv, struct vzm_args *out) {
    memset(out, 0, sizeof(*out));
    out->data_start_idx = 2;
    if (argc < 2) return;

    const char *c1 = argv[1];
    if (strcmp(c1, "rule") == 0 && argc >= 3) {
        const char *c2 = argv[2];
        if (strcmp(c2, "add") == 0) out->action = ACTION_RULE_ADD;
        else if (strcmp(c2, "del") == 0) out->action = ACTION_RULE_DEL;
        else if (strcmp(c2, "list") == 0) out->action = ACTION_RULE_LIST;
        else if (strcmp(c2, "clear") == 0) out->action = ACTION_RULE_CLEAR;
        out->data_start_idx = 3;
    } else if (strcmp(c1, "uid") == 0 && argc >= 3) {
        const char *c2 = argv[2];
        if (strcmp(c2, "add") == 0) out->action = ACTION_UID_ADD;
        else if (strcmp(c2, "del") == 0) out->action = ACTION_UID_DEL;
        else if (strcmp(c2, "list") == 0) out->action = ACTION_UID_LIST;
        else if (strcmp(c2, "clear") == 0) out->action = ACTION_UID_CLEAR;
        else if (strcmp(c2, "block_isolated") == 0) out->action = ACTION_BLOCK_ISOLATED_UIDS;
        out->data_start_idx = 3;
    } else if (strcmp(c1, "clear") == 0) {
        if (argc >= 3 && strcmp(argv[2], "rules") == 0) out->action = ACTION_RULE_CLEAR;
        else if (argc >= 3 && strcmp(argv[2], "uid") == 0) out->action = ACTION_UID_CLEAR;
        else out->action = ACTION_CLEAR_ALL;
        out->data_start_idx = (argc >= 3) ? 3 : 2;
    } else if (strcmp(c1, "module") == 0 && argc >= 3) {
        const char *c2 = argv[2];
        if (strcmp(c2, "load") == 0) out->action = ACTION_MODULE_LOAD;
        else if (strcmp(c2, "unload") == 0) out->action = ACTION_MODULE_UNLOAD;
        else if (strcmp(c2, "list") == 0) out->action = ACTION_MODULE_LIST;
        out->data_start_idx = 3;
        for (int i = 3; i < argc; i++) {
            const char *a = argv[i];
            if (strncmp(a, "--targets=", 10) == 0) out->mod_targets = a + 10;
            else if (strncmp(a, "--only=", 7) == 0) out->mod_only = a + 7;
            else if (strcmp(a, "--json") == 0) out->is_json = 1;
            else if (!out->mod_path) out->mod_path = a;
        }
    } else if (strcmp(c1, "add") == 0 || strcmp(c1, "a") == 0) {
        out->action = ACTION_RULE_ADD;
    } else if (strcmp(c1, "w") == 0 || strcmp(c1, "whiteout") == 0) {
        out->action = ACTION_RULE_ADD;
        out->is_whiteout = 1;
    } else if (strcmp(c1, "del") == 0 || strcmp(c1, "d") == 0) {
        out->action = ACTION_RULE_DEL;
    } else if (strcmp(c1, "block") == 0 || strcmp(c1, "b") == 0) {
        out->action = ACTION_UID_ADD;
    } else if (strcmp(c1, "unblock") == 0 || strcmp(c1, "u") == 0) {
        out->action = ACTION_UID_DEL;
    } else if (strcmp(c1, "list") == 0 || strcmp(c1, "l") == 0) {
        if (argc >= 3 && strcmp(argv[2], "uid") == 0) {
            out->action = ACTION_UID_LIST;
            out->data_start_idx = 3;
        } else {
            out->action = ACTION_RULE_LIST;
        }
    } else if (strcmp(c1, "version") == 0 || strcmp(c1, "v") == 0 || strcmp(c1, "-v") == 0) {
        out->action = ACTION_VERSION;
    }
}

int main(int argc, char **argv) {
    /* Fast-path single-shot advisory lock without touching workspace */
    if (argc == 2 && strcmp(argv[1], "--try-lock") == 0) {
        if (flock(STDIN_FILENO, LOCK_EX | LOCK_NB) == 0) return 0;
        return errno == EWOULDBLOCK ? 1 : 2;
    }

    int exit_code = 1;
    struct vzm_workspace workspace;
    struct vzm_payload *payload = &workspace.payload;
    struct vzm_args args;

    vzm_parse_cli(argc, argv, &args);
    payload->magic = VZM_MAGIC_SIG;

    if (args.action == ACTION_MODULE_LIST) {
        return vzm_cmd_module_list(&workspace, &args);
    }
    if (args.action == ACTION_MODULE_LOAD || args.action == ACTION_MODULE_UNLOAD) {
        return vzm_cmd_module_load_or_unload(&workspace, &args, args.action == ACTION_MODULE_LOAD);
    }

    const char *stack_pos[128];
    const char **heap_pos = NULL;
    const char **pos_args = stack_pos;
    int pos_cap = (int)(sizeof(stack_pos) / sizeof(stack_pos[0]));
    int p_count = 0;
    int needs_cwd = 0;

    if (argc > pos_cap) {
        heap_pos = (const char **)malloc((size_t)argc * sizeof(const char *));
        if (!heap_pos) return 1;
        pos_args = heap_pos;
        pos_cap = argc;
    }

    if (argc >= 2) {
        for (int i = args.data_start_idx; i < argc; i++) {
            const char *tok = argv[i];
            if (tok[0] == '/') {
                pos_args[p_count++] = tok;
            } else if (strcmp(tok, "--uid") == 0) {
                unsigned int uid = 0;
                if (i + 1 >= argc || vzm_parse_uid(argv[++i], &uid)) {
                    vzm_print_lit("vzm: invalid --uid value\n");
                    goto do_exit;
                }
                args.target_uid = uid;
                args.target_uid_end = uid;
            } else if (strcmp(tok, "--uid-range") == 0) {
                const char *s = (i + 1 < argc) ? argv[++i] : "";
                if (strcmp(s, "all") == 0) {
                    args.target_uid = 0;
                    args.target_uid_end = 0xFFFFFFFFU;
                } else if (vzm_parse_uid_range(s, &args.target_uid, &args.target_uid_end)) {
                    vzm_print_lit("vzm: invalid --uid-range value\n");
                    goto do_exit;
                }
            } else if (strcmp(tok, "--uid-excluded") == 0) {
                if (i + 1 >= argc || vzm_parse_uid_range(argv[++i], &args.deny_start, &args.deny_end)) {
                    vzm_print_lit("vzm: invalid --uid-excluded value\n");
                    goto do_exit;
                }
            } else if (strcmp(tok, "--json") == 0 || strcmp(tok, "json") == 0) {
                args.is_json = 1;
            } else if (strcmp(tok, "--whiteout") == 0) {
                args.is_whiteout = 1;
            } else if (strcmp(tok, "--opaque") == 0) {
                args.is_opaque = 1;
            } else {
                if (args.action == ACTION_RULE_ADD || args.action == ACTION_RULE_DEL) {
                    needs_cwd = 1;
                }
                pos_args[p_count++] = tok;
            }
        }
    }

    switch (args.action) {
        case ACTION_RULE_ADD:
        case ACTION_RULE_DEL: {
            if (args.action == ACTION_RULE_ADD && args.is_whiteout && args.is_opaque) {
                vzm_print_lit("vzm: --whiteout and --opaque flags are mutually exclusive\n");
                goto do_exit;
            }
            if (args.deny_start || args.deny_end) {
                if (!args.deny_start || !args.deny_end) {
                    vzm_print_lit("vzm: --uid-excluded requires a valid range\n");
                    goto do_exit;
                }
                if (args.deny_start < args.target_uid || args.deny_end > args.target_uid_end) {
                    vzm_print_lit("vzm: --uid-excluded must be inside --uid / --uid-range\n");
                    goto do_exit;
                }
            }
            int step = (args.action == ACTION_RULE_ADD && !args.is_whiteout) ? 2 : 1;
            if (p_count == 0) {
                exit_code = 0;
                goto do_exit;
            }
            if (p_count % step != 0) {
                vzm_print_lit("vzm: paths must be supplied in <vpath> <rpath> pairs\n");
                goto do_exit;
            }

            const char *cwd = "/";
            if (needs_cwd) {
                cwd = getcwd(workspace.cwd, sizeof(workspace.cwd));
                if (!cwd) {
                    exit_code = vzm_print_errno("getcwd", -errno);
                    goto do_exit;
                }
            }

            payload->cmd = (args.action == ACTION_RULE_DEL) ? VZM_CMD_DEL_RULE : VZM_CMD_ADD_RULE;
            payload->arg1 = 0;
            payload->data_size = 0;
            exit_code = 0;

            unsigned int flags = (args.is_whiteout ? VZM_FLAG_WHITEOUT : 0U) |
                                 (args.is_opaque ? VZM_FLAG_OPAQUE : 0U);
            for (int i = 0; i + step - 1 < p_count; i += step) {
                int rc = vzm_queue_rule(payload, &args, flags, cwd, pos_args[i],
                                        step == 2 ? pos_args[i + 1] : NULL);
                exit_code |= (rc == -E2BIG) ? 3 : (rc < 0);
            }
            exit_code |= (vzm_flush_rules(payload) < 0);
            break;
        }

        case ACTION_UID_ADD:
        case ACTION_UID_DEL: {
            if (p_count < 1) goto do_exit;
            payload->cmd = (args.action == ACTION_UID_ADD) ? VZM_CMD_ADD_UID : VZM_CMD_DEL_UID;
            exit_code = 0;
            for (int i = 0; i < p_count; i++) {
                unsigned int uid = 0;
                if (vzm_parse_uid(pos_args[i], &uid)) {
                    vzm_print_lit("vzm: invalid uid value\n");
                    exit_code = 1;
                    goto do_exit;
                }
                payload->target_uid = uid;
                exit_code |= (vzm_send_payload(payload) < 0);
            }
            break;
        }

        case ACTION_BLOCK_ISOLATED_UIDS: {
            if (p_count == 0) {
                payload->cmd = VZM_CMD_GET_ISOLATED_STATE;
                exit_code = (vzm_send_payload(payload) < 0);
                if (exit_code == 0 && payload->data_size > 0 && payload->data_size <= sizeof(payload->buffer)) {
                    vzm_print_strn(payload->buffer, payload->data_size);
                }
            } else {
                payload->cmd = VZM_CMD_BLOCK_ISOLATED_UIDS;
                if (strcmp(pos_args[0], "on") == 0 || strcmp(pos_args[0], "1") == 0) {
                    payload->arg1 = 1;
                } else if (strcmp(pos_args[0], "off") == 0 || strcmp(pos_args[0], "0") == 0) {
                    payload->arg1 = 0;
                } else {
                    goto do_exit;
                }
                exit_code = (vzm_send_payload(payload) < 0);
            }
            break;
        }

        case ACTION_CLEAR_ALL: {
            payload->cmd = VZM_CMD_CLEAR_ALL;
            exit_code = (vzm_send_payload(payload) < 0);
            break;
        }

        case ACTION_RULE_CLEAR:
        case ACTION_UID_CLEAR: {
            payload->cmd = (args.action == ACTION_RULE_CLEAR) ? VZM_CMD_CLEAR_RULES : VZM_CMD_CLEAR_UIDS;
            exit_code = (vzm_send_payload(payload) < 0);
            break;
        }

        case ACTION_VERSION: {
            payload->cmd = VZM_CMD_GET_VERSION;
            if (vzm_send_payload(payload) == 0 && payload->data_size < sizeof(payload->buffer)) {
                payload->buffer[payload->data_size++] = '\n';
                vzm_print_strn(payload->buffer, payload->data_size);
                exit_code = 0;
            }
            break;
        }

        case ACTION_RULE_LIST:
        case ACTION_UID_LIST: {
            struct vzm_output output = { workspace.cwd, 0, sizeof(workspace.cwd), STDOUT_FILENO };
            int is_uids = (args.action == ACTION_UID_LIST);
            if (is_uids) args.is_json = 1;
            if (args.is_json) vzm_out_lit(&output, "[\n");
            int offset = 2;

            payload->cmd = is_uids ? VZM_CMD_GET_UIDS : VZM_CMD_GET_LIST;
            payload->arg1 = 0;
            do {
                exit_code = (vzm_send_payload(payload) < 0);
                if (exit_code || payload->data_size == 0) break;

                const char *data = payload->buffer;
                size_t total = payload->data_size;
                size_t pos = 0;

                while (pos < total) {
                    if (is_uids) {
                        if (pos + 4 > total) break;
                        unsigned int uid = 0;
                        memcpy(&uid, data + pos, sizeof(uid));
                        pos += 4;
                        if (offset == 0) vzm_out_lit(&output, ",\n");
                        vzm_out_lit(&output, "  ");
                        vzm_out_uint(&output, uid);
                        offset = 0;
                    } else {
                        if (pos + sizeof(struct vzm_rule_hdr) > total) break;
                        struct vzm_rule_hdr h;
                        memcpy(&h, data + pos, sizeof(h));
                        pos += sizeof(h);
                        if (pos + h.v_len + h.r_len > total) break;

                        const char *v = data + pos;
                        pos += h.v_len;
                        const char *r = data + pos;
                        pos += h.r_len;

                        int is_white = (h.flags & VZM_FLAG_WHITEOUT) != 0;
                        int is_vdir  = (h.flags & VZM_FLAG_VIRTUAL_DIR) != 0;
                        int is_opaq  = (h.flags & VZM_FLAG_OPAQUE) != 0;

                        if (args.is_json) {
                            vzm_out_lit_off(&output, ",\n  {\n    \"virtual\": \"", offset);
                            offset = 0;
                            vzm_out_json_strn(&output, v, h.v_len);
                            if (is_white) {
                                vzm_out_lit(&output, "\",\n    \"whiteout\": true");
                            } else if (is_vdir) {
                                vzm_out_lit(&output, "\",\n    \"virtual_dir\": true");
                            } else {
                                vzm_out_lit(&output, "\",\n    \"real\": \"");
                                vzm_out_json_strn(&output, r, h.r_len);
                                vzm_out_lit(&output, "\"");
                                if (is_opaq) vzm_out_lit(&output, ",\n    \"opaque\": true");
                            }
                            if (h.uid || h.uid_end || h.deny_start || h.deny_end) {
                                if (h.uid == 0 && h.uid_end == 0) {
                                    vzm_out_lit(&output, ",\n    \"default\": true");
                                } else {
                                    vzm_out_lit(&output, ",\n    \"uid\": ");
                                    vzm_out_uint(&output, h.uid);
                                    vzm_out_lit(&output, ",\n    \"uid_end\": ");
                                    vzm_out_uint(&output, h.uid_end);
                                }
                                if (h.deny_start) {
                                    vzm_out_lit(&output, ",\n    \"deny_start\": ");
                                    vzm_out_uint(&output, h.deny_start);
                                    vzm_out_lit(&output, ",\n    \"deny_end\": ");
                                    vzm_out_uint(&output, h.deny_end);
                                }
                            }
                            vzm_out_lit(&output, "\n  }");
                        } else {
                            vzm_out_write(&output, v, h.v_len);
                            if (is_white) {
                                vzm_out_lit(&output, " (whiteout)");
                            } else if (is_vdir) {
                                vzm_out_lit(&output, " (virtual dir)");
                            } else {
                                vzm_out_lit(&output, " -> ");
                                vzm_out_write(&output, r, h.r_len);
                                if (is_opaq) vzm_out_lit(&output, " (opaque)");
                            }
                            if (h.uid || h.uid_end) {
                                vzm_out_lit(&output, " [UID: ");
                                if (h.uid == h.uid_end) {
                                    vzm_out_uint(&output, h.uid);
                                } else {
                                    vzm_out_uint(&output, h.uid);
                                    vzm_out_lit(&output, "-");
                                    vzm_out_uint(&output, h.uid_end);
                                }
                                if (h.deny_start) {
                                    vzm_out_lit(&output, " excl ");
                                    if (h.deny_start == h.deny_end) {
                                        vzm_out_uint(&output, h.deny_start);
                                    } else {
                                        vzm_out_uint(&output, h.deny_start);
                                        vzm_out_lit(&output, "-");
                                        vzm_out_uint(&output, h.deny_end);
                                    }
                                }
                                vzm_out_lit(&output, "]");
                            }
                            vzm_out_lit(&output, "\n");
                        }
                    }
                }
            } while (payload->arg1 != ~0U);

            if (args.is_json) vzm_out_lit(&output, "\n]\n");
            vzm_out_flush(&output);
            break;
        }

        case ACTION_NONE:
        default: {
            vzm_print_lit(
                "VoidZMount CLI (vzm) - Lightweight VFS Userspace Tool:\n\n"
                "Rule Commands:\n"
                "  vzm rule add <virtual_path> <real_path>  Add a path redirection\n"
                "  vzm rule add --whiteout <virtual_path>   Hide/whiteout a path\n"
                "  vzm rule add --opaque <virtual_dir> <real_dir>\n"
                "                                           Add an opaque dir redirect\n"
                "  vzm rule add [--uid <u> | --uid-range <a>-<b> | --uid-range all]\n"
                "               [--uid-excluded <c>-<d>] <vpath> <rpath>\n"
                "                                           Scope rule to a UID set\n"
                "  vzm rule del [UID options] <vpath>       Delete matching rule\n"
                "  vzm rule list [--json]                   List active rules\n"
                "  vzm rule clear                           Clear all rules\n\n"
                "Module Commands:\n"
                "  vzm module load <mod_path> [--targets=\"system vendor ...\"]\n"
                "  vzm module unload <mod_path> [same --targets]\n"
                "  vzm module list [--json] [--only=<a,b,...>]\n\n"
                "UID Commands (Stealth / Isolation):\n"
                "  vzm uid add <uid>                        Add app UID to exception list\n"
                "  vzm uid del <uid>                        Remove app UID from exceptions\n"
                "  vzm uid list                             List all isolated UIDs\n"
                "  vzm uid clear                            Clear all isolated UIDs\n"
                "  vzm uid block_isolated [on/1 | off/0]    Toggle isolated process blocking\n\n"
                "General Commands:\n"
                "  vzm clear all                            Clear all rules and UIDs\n"
                "  vzm version, v, -v                       Show kernel driver version\n"
            );
            break;
        }
    }

do_exit:
    free(heap_pos);
    return exit_code;
}