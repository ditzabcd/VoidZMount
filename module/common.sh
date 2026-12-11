#!/system/bin/sh
# Shared helpers for VoidZMount (static rules + NoMount-derived metamodule)

VZM_DATA="/data/adb/voidzmount"
VZM_CONFIG="$VZM_DATA/config/rules.conf"
LOADER="$MODDIR/bin/vzm-helper"
BOOT_SEMAPHORE="$VZM_DATA/.booting"
PROP_FILE="$MODDIR/module.prop"
BASE_DESC="Lightweight kernel-level VFS path redirection metamodule."

klog()     { echo "<6>voidzmount: $*" > /dev/kmsg; }
klogwarn() { echo "<4>voidzmount: $*" > /dev/kmsg; }
klogerr()  { echo "<3>voidzmount: $*" > /dev/kmsg; }

try() {
    local out
    out=$("$@" 2>&1) && return 0
    klogerr "$1 failed: $(echo "$out" | head -n 3 | tr '\n' ' ')"
    return 1
}

disable_module() {
    [ -d "$VZM_DATA" ] || mkdir -p "$VZM_DATA"
    touch "$VZM_DATA/disable"
    sed -i "s|^description=.*|description=[$1] $BASE_DESC|" "$PROP_FILE" 2>/dev/null
    rm -f "$BOOT_SEMAPHORE"
}

set_prop_desc() {
    sed -i "s|^description=.*|description=$1|" "$PROP_FILE" 2>/dev/null
}

ensure_config() {
    [ -f "$VZM_CONFIG" ] && return 0
    [ -f "$MODDIR/config/rules.conf" ] || return 1
    mkdir -p "${VZM_CONFIG%/*}" || return 1
    cp -f "$MODDIR/config/rules.conf" "$VZM_CONFIG"
}

load_ko() {
    local ko="$1" out root_cmd=""

    [ -f "$ko" ] || return 1

    if command -v ksud >/dev/null 2>&1 && ksud -h 2>&1 | grep -qE '(^|[[:space:]])insmod([[:space:]]|$)'; then
        root_cmd="ksud"
    elif command -v apd >/dev/null 2>&1 && apd -h 2>&1 | grep -qE '(^|[[:space:]])insmod([[:space:]]|$)'; then
        root_cmd="apd"
    fi

    if [ -n "$root_cmd" ]; then
        out=$("$root_cmd" insmod "$ko" 2>&1)
        "$LOADER" --probe >/dev/null 2>&1 && return 0
        case "$out" in *[Ff]"ile exists"*) klogwarn "$root_cmd: module already loaded";; esac
        klogwarn "$root_cmd insmod failed: $(echo "$out" | head -n 2 | tr '\n' ' ')"
        rmmod voidzmount 2>/dev/null
    fi

    if [ -x "$MODDIR/lkm/lkmloader" ]; then
        out=$("$MODDIR/lkm/lkmloader" "$ko" 2>&1)
        "$LOADER" --probe >/dev/null 2>&1 && return 0
        klogerr "lkmloader failed: $(echo "$out" | head -n 2 | tr '\n' ' ')"
    fi
    return 1
}

_lock_acquire() {
    local n=0
    [ -x "$LOADER" ] || return 1
    command exec 9>>"$1" || return 1
    until "$LOADER" --try-lock <&9; do
        if [ "$?" -ne 1 ] || [ "$((n += 1))" -ge "$2" ]; then
            _lock_release
            return 1
        fi
        sleep 1
    done
}

_lock_release() { exec 9>&-; }

bootloop_check() {
    if ! _lock_acquire "$VZM_DATA/.boot.flock" 15; then
        klogerr "failed to acquire boot lock"
        return 1
    fi

    local current prev
    current=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)
    [ -z "$current" ] && current="fallback-$(date +%s)"

    if [ -f "$BOOT_SEMAPHORE" ] && [ -s "$BOOT_SEMAPHORE" ]; then
        prev=$(cat "$BOOT_SEMAPHORE" 2>/dev/null || echo "MISSING")
        if [ "$prev" != "$current" ]; then
            klogerr "Bootloop detected (prev=$prev current=$current)"
            _lock_release
            disable_module "Bootloop prevented"
            return 1
        fi
    else
        klog "boot semaphore created"
        echo "$current" > "$BOOT_SEMAPHORE"
    fi

    _lock_release
    return 0
}

pick_driver() {
    local kver akver ko
    kver=$(uname -r | cut -d. -f1,2)
    akver=$(uname -r | grep -oE 'android[0-9]+' | head -n 1)

    load_ko "$MODDIR/lkm/voidzmount.ko" && return 0
    if [ -n "$akver" ]; then
        load_ko "$MODDIR/lkm/voidzmount-$akver-$kver.ko" && return 0
    fi
    for ko in "$MODDIR"/lkm/voidzmount-*-"$kver".ko; do
        [ -f "$ko" ] || continue
        load_ko "$ko" && return 0
    done
    if load_ko "$MODDIR/lkm/voidzmount-prev.ko"; then
        mv -f "$MODDIR/lkm/voidzmount-prev.ko" "$MODDIR/lkm/voidzmount.ko" 2>/dev/null
        return 0
    fi
    return 1
}

ensure_lkm_loaded() {
    if ! _lock_acquire "$VZM_DATA/.lkm.flock" 60; then
        klogerr "failed to acquire LKM lock"
        return 1
    fi

    if "$LOADER" --probe >/dev/null 2>&1; then
        _lock_release
        return 0
    fi

    klog "loading LKM"
    if ! pick_driver; then
        klogerr "LKM load failed"
        _lock_release
        return 1
    fi
    klog "LKM loaded"
    _lock_release
    return 0
}
