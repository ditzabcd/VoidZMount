#!/system/bin/sh
# Shared helpers for VoidZMount (static configuration, no runtime CLI)

VZM_DATA="/data/adb/voidzmount"
VZM_CONFIG="$VZM_DATA/config/rules.conf"
PROP_FILE="$MODDIR/module.prop"
BASE_DESC="Lightweight kernel-level VFS path redirection metamodule."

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

driver_present() {
    [ -d /sys/module/voidzmount ]
}

KSUD=""
APD=""
if command -v ksud >/dev/null 2>&1; then
    KSUD=ksud
elif [ -x /data/adb/ksu/bin/ksud ]; then
    KSUD=/data/adb/ksu/bin/ksud
fi
if command -v apd >/dev/null 2>&1; then
    APD=apd
elif [ -x /data/adb/ap/bin/apd ]; then
    APD=/data/adb/ap/bin/apd
fi

ensure_config() {
    [ -f "$VZM_CONFIG" ] && return 0
    [ -f "$MODDIR/config/rules.conf" ] || return 1
    mkdir -p "${VZM_CONFIG%/*}" || return 1
    cp -f "$MODDIR/config/rules.conf" "$VZM_CONFIG"
}

load_ko() {
    local ko="$1"
    [ -f "$ko" ] || return 1
    driver_present && return 0

    if [ -n "$KSUD" ]; then
        "$KSUD" insmod "$ko" >/dev/null 2>&1
    elif [ -n "$APD" ]; then
        "$APD" insmod "$ko" >/dev/null 2>&1
    fi
    driver_present && return 0

    if [ -x "$MODDIR/lkm/lkmloader" ]; then
        "$MODDIR/lkm/lkmloader" "$ko" >/dev/null 2>&1
    fi
    driver_present
}
