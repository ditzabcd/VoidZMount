#!/system/bin/sh
ui_print "- Using VoidZMount metainstall"
install_module
ui_print "- Installation complete"

metamodule_hot_install() {
    [ "$KSU" = "true" ] || return 0
    [ -n "$MODID" ] || return 0

    MODDIR_INTERNAL="/data/adb/modules/$MODID"
    MODPATH_INTERNAL="/data/adb/modules_update/$MODID"
    VZM_ACTIVE_BIN="/data/adb/modules/voidzmount/bin/vzm"

    [ -d "$MODDIR_INTERNAL" ] && [ -d "$MODPATH_INTERNAL" ] || return 0

    rm -rf "$MODDIR_INTERNAL"
    mv -f "$MODPATH_INTERNAL" "$MODDIR_INTERNAL"

    if [ -n "$MODULE_HOT_RUN_SCRIPT" ] && [ -f "$MODDIR_INTERNAL/$MODULE_HOT_RUN_SCRIPT" ]; then
        sh "$MODDIR_INTERNAL/$MODULE_HOT_RUN_SCRIPT"
    fi

    if [ -x "$VZM_ACTIVE_BIN" ] && [ ! -f "/data/adb/voidzmount/disable" ]; then
        if [ ! -f "$MODDIR_INTERNAL/disable" ] && [ ! -f "$MODDIR_INTERNAL/skip_mount" ]; then
            "$VZM_ACTIVE_BIN" module load "$MODDIR_INTERNAL" >/dev/null 2>&1 || true
        fi
    fi

    mkdir -p "$MODPATH_INTERNAL"
    cat "$MODDIR_INTERNAL/module.prop" > "$MODPATH_INTERNAL/module.prop"

    (
        sleep 2
        rm -rf "$MODDIR_INTERNAL/update" "$MODPATH_INTERNAL"
    ) &

    ui_print "- Hot install applied via VoidZMount VFS."
}

if [ "$KSU_HAS_HOT_INSTALL" != "true" ] && [ "$MODULE_HOT_INSTALL_REQUEST" = "true" ]; then
    metamodule_hot_install
fi