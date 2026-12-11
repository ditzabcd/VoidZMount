#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

MODULES_DIR="/data/adb/modules"

[ -d "$VZM_DATA" ] || mkdir -p "$VZM_DATA"
if [ -f "$VZM_DATA/disable" ]; then
    exit 0
fi

if ! bootloop_check; then
    exit 1
fi

if ! ensure_lkm_loaded; then
    disable_module "Kernel VFS driver missing"
    exit 1
fi

if ! _lock_acquire "$VZM_DATA/.inject.flock" 120; then
    klogerr "failed to acquire injection lock"
    exit 1
fi
trap 'exit 1' INT TERM

klog "module injection started"
set -o pipefail
status=0

for mod_path in "$MODULES_DIR"/*; do
    [ -d "$mod_path" ] || continue
    mod_name="${mod_path##*/}"
    [ "$mod_name" = "voidzmount" ] && continue

    if [ -f "$mod_path/disable" ] || [ -f "$mod_path/remove" ] || [ -f "$mod_path/skip_mount" ]; then
        klog "skipped module $mod_name"
        continue
    fi

    klog "injecting module $mod_name"
    "$LOADER" module load "$mod_path" || status=1
done

if [ "$status" -eq 0 ]; then
    klog "module injection completed"
    set_prop_desc "$BASE_DESC"
else
    klogerr "module injection completed with errors"
fi

exit "$status"
