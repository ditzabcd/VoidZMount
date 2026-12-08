#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

[ -f "$VZM_DATA/disable" ] && exit 0

ensure_config

if ! load_ko "$MODDIR/lkm/voidzmount.ko"; then
    set_prop_desc "[Kernel VFS driver missing] $BASE_DESC"
    exit 1
fi

exit 0
