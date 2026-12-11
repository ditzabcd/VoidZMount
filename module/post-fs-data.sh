#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

[ -d "$VZM_DATA" ] || mkdir -p "$VZM_DATA"
[ -f "$VZM_DATA/disable" ] && exit 0

ensure_config || klogwarn "default config missing; continuing with module injection only"

if ! bootloop_check; then
    exit 1
fi

if ! ensure_lkm_loaded; then
    disable_module "Kernel VFS driver missing"
    exit 1
fi

set_prop_desc "$BASE_DESC"

# KernelSU runs metamount.sh itself after all post-fs-data scripts. APatch has
# no metamodule hook, so run the same injection once here (adapter, unverified).
if [ "$KSU" != "true" ] && { [ "$APATCH" = "true" ] || [ -x /data/adb/ap/bin/apd ]; }; then
    "$MODDIR/metamount.sh" || klogwarn "module injection failed"
fi

exit 0
