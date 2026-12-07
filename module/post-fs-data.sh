#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

[ -d "$VZM_DATA" ] || mkdir -p "$VZM_DATA"

if [ -f "$VZM_DATA/disable" ]; then
    exit 0
fi

bootloop_check || exit 1

if ! ensure_lkm_loaded; then
    disable_module "Kernel VFS driver missing"
    exit 1
fi

exit 0