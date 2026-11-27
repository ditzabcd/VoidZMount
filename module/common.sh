#!/system/bin/sh
# Shared runtime helpers for VoidZMount

VZM_DATA="/data/adb/voidzmount"
VZM_BIN="$MODDIR/bin/vzm"
BOOT_SEMAPHORE="$VZM_DATA/.booting"
DUMP_RULES_FLAG="$VZM_DATA/dump_rules"
PROP_FILE="$MODDIR/module.prop"
BASE_DESC="Lightweight kernel-level VFS path redirection metamodule."

klog()     { printf '<6>voidzmount: %s\n' "$*" > /dev/kmsg 2>/dev/null; }
klogwarn() { printf '<4>voidzmount: %s\n' "$*" > /dev/kmsg 2>/dev/null; }
klogerr()  { printf '<3>voidzmount: %s\n' "$*" > /dev/kmsg 2>/dev/null; }

set_prop_desc() {
    [ -f "$PROP_FILE" ] || return 0
    local tmp="$PROP_FILE.tmp" line found=0
    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in
            description=*)
                if [ "$line" = "description=$1" ]; then
                    rm -f "$tmp"
                    return 0
                fi
                printf 'description=%s\n' "$1"
                found=1
                ;;
            *)
                printf '%s\n' "$line"
                ;;
        esac
    done < "$PROP_FILE" > "$tmp" && {
        [ "$found" -eq 0 ] && printf 'description=%s\n' "$1" >> "$tmp"
        mv -f "$tmp" "$PROP_FILE"
    } || rm -f "$tmp"
}

disable_module() {
    : > "$VZM_DATA/disable"
    set_prop_desc "[$1] $BASE_DESC"
    rm -f "$BOOT_SEMAPHORE"
}

load_ko() {
    local ko="$1"
    [ -f "$ko" ] || return 1

    if command -v ksud >/dev/null 2>&1; then
        if ksud insmod "$ko" >/dev/null 2>&1 && "$VZM_BIN" version >/dev/null 2>&1; then
            return 0
        fi
        rmmod voidzmount 2>/dev/null
    elif command -v apd >/dev/null 2>&1; then
        if apd insmod "$ko" >/dev/null 2>&1 && "$VZM_BIN" version >/dev/null 2>&1; then
            return 0
        fi
        rmmod voidzmount 2>/dev/null
    fi

    if [ -x "$MODDIR/lkm/lkmloader" ] && "$MODDIR/lkm/lkmloader" "$ko" >/dev/null 2>&1 && "$VZM_BIN" version >/dev/null 2>&1; then
        return 0
    fi

    klogerr "LKM load failed: ${ko##*/}"
    return 1
}

_lock_acquire() {
    local n=0 rc=0
    command exec 9>>"$1" || return 1
    while :; do
        "$VZM_BIN" --try-lock <&9
        rc=$?
        [ "$rc" -eq 0 ] && return 0
        if [ "$rc" -ne 1 ] || [ "$((n += 1))" -ge "$2" ]; then
            _lock_release
            return 1
        fi
        sleep 1
    done
}

_lock_release() {
    exec 9>&-
}

bootloop_check() {
    if ! _lock_acquire "$VZM_DATA/.boot.flock" 15; then
        klogerr "failed to acquire boot lock"
        return 1
    fi

    local current="" prev=""
    read -r current < /proc/sys/kernel/random/boot_id 2>/dev/null
    [ -z "$current" ] && current="fallback-$(date +%s)"

    if [ -s "$BOOT_SEMAPHORE" ]; then
        read -r prev < "$BOOT_SEMAPHORE" 2>/dev/null
        [ -z "$prev" ] && prev="MISSING"
        if [ "$prev" != "$current" ]; then
            klogerr "Bootloop detected (prev=$prev current=$current)"
            _lock_release
            disable_module "Bootloop Prevented"
            return 1
        fi
    else
        klog "Boot guard armed"
        printf '%s\n' "$current" > "$BOOT_SEMAPHORE"
    fi

    _lock_release
    return 0
}

ensure_lkm_loaded() {
    "$VZM_BIN" version >/dev/null 2>&1 && return 0

    if ! _lock_acquire "$VZM_DATA/.lkm.flock" 60; then
        klogerr "failed to acquire LKM lock"
        return 1
    fi

    if "$VZM_BIN" version >/dev/null 2>&1; then
        _lock_release
        return 0
    fi

    klog "Loading LKM..."
    if ! load_ko "$MODDIR/lkm/voidzmount.ko"; then
        _lock_release
        return 1
    fi

    klog "LKM ready"
    _lock_release
    return 0
}

dump_all_rules_logcat() {
    log -t voidzmount -p i "rules dump started ($*)"
    "$VZM_BIN" rule list 2>&1 | {
        buf=""
        n=0
        while IFS= read -r line; do
            [ -n "$line" ] || continue
            if [ -n "$buf" ] && [ $(( ${#buf} + ${#line} + 3 )) -gt 900 ]; then
                log -t voidzmount -p i "$buf"
                buf="$line"
            else
                buf="${buf:+$buf ; }$line"
            fi
            n=$((n + 1))
        done
        [ -n "$buf" ] && log -t voidzmount -p i "$buf"
        log -t voidzmount -p i "rules dump end (total $n rules)"
    }
}