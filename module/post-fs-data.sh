#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

[ -d "$VZM_DATA" ] || mkdir -p "$VZM_DATA"

if [ -f "$VZM_DATA/disable" ]; then
    klog "Skipped init (safe mode active)"
    exit 0
fi

bootloop_check || exit 1

if ! ensure_lkm_loaded; then
    disable_module "Kernel VFS driver missing"
    exit 1
fi

klog "Kernel VFS API ready (post-fs-data)"
exit 0