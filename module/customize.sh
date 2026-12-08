#!/system/bin/sh
ui_print " "
ui_print "======================================="
ui_print "              VoidZMount               "
ui_print "  Lightweight Kernel VFS Metamodule    "
ui_print "======================================="
ui_print " "

ARCH_BIN="$ARCH"
LOADER_BIN="$ARCH_BIN"
[ "$LOADER_BIN" = "arm64" ] && LOADER_BIN="aarch64"
ui_print "- Architecture: $ARCH_BIN"
if [ "$ARCH_BIN" != "arm64" ] && [ "$ARCH_BIN" != "arm" ]; then
    abort "! Unsupported architecture: $ARCH_BIN (arm64 or armv7 required)"
fi
[ "$ARCH_BIN" = "arm" ] && ui_print "  [!] armv7 kernel: no matching LKM is currently built"

if [ "$KSU" = "true" ] || command -v ksud >/dev/null 2>&1 || [ -x /data/adb/ksu/bin/ksud ]; then
    ROOT_IMP=ksu
    ui_print "- Root manager: KernelSU"
elif [ "$APATCH" = "true" ] || command -v apd >/dev/null 2>&1 || [ -x /data/adb/ap/bin/apd ]; then
    ROOT_IMP=ap
    ui_print "- Root manager: APatch"
else
    abort "! Unsupported root environment"
fi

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

if [ -f "$MODPATH/bin/lkmloader-$LOADER_BIN" ]; then
    mkdir -p "$MODPATH/lkm"
    mv -f "$MODPATH/bin/lkmloader-$LOADER_BIN" "$MODPATH/lkm/lkmloader"
    set_perm "$MODPATH/lkm/lkmloader" 0 0 0755
fi
rm -rf "$MODPATH/bin"

VZM_DATA="/data/adb/voidzmount"
VZM_CONFIG="$VZM_DATA/config/rules.conf"
mkdir -p "$VZM_DATA/config"
if [ ! -f "$VZM_CONFIG" ]; then
    cp -f "$MODPATH/config/rules.conf" "$VZM_CONFIG"
fi
set_perm "$VZM_DATA/config" 0 0 0755
set_perm "$VZM_CONFIG" 0 0 0644

driver_present() {
    [ -d /sys/module/voidzmount ]
}

try_load_ko() {
    local ko="$1" out=""

    if [ -n "$KSUD" ]; then
        out=$("$KSUD" insmod "$ko" 2>&1)
        case "$out" in *[Ff]"ile exists"*) return 0 ;; esac
        driver_present && return 0
    fi

    if [ -n "$APD" ]; then
        out=$("$APD" insmod "$ko" 2>&1)
        case "$out" in *[Ff]"ile exists"*) return 0 ;; esac
        driver_present && return 0
    fi

    if [ -x "$MODPATH/lkm/lkmloader" ]; then
        out=$("$MODPATH/lkm/lkmloader" "$ko" 2>&1)
        case "$out" in *[Ff]"ile exists"*) return 0 ;; esac
        driver_present && return 0
    fi

    [ -n "$out" ] && ui_print "  [!] Driver load output: $out"
    return 1
}

load_ko_for_kernel() {
    local kver="$1" akver="$2"
    local exact="$MODPATH/lkm/voidzmount-${akver}-${kver}.ko"
    local found=0 mod

    if [ -n "$akver" ] && [ -f "$exact" ]; then
        found=1
        ui_print "  [*] Trying: ${exact##*/}"
        if try_load_ko "$exact"; then
            mv -f "$exact" "$MODPATH/lkm/voidzmount.ko"
            return 0
        fi
    fi

    for mod in "$MODPATH"/lkm/voidzmount*-"${kver}.ko"; do
        [ -f "$mod" ] || continue
        [ "$mod" = "$exact" ] && continue
        found=1
        ui_print "  [*] Trying fallback: ${mod##*/}"
        if try_load_ko "$mod"; then
            mv -f "$mod" "$MODPATH/lkm/voidzmount.ko"
            return 0
        fi
    done

    [ "$found" -eq 0 ] && return 2
    return 1
}

OLD_MODPATH="/data/adb/modules/voidzmount"
KREL=$(uname -r)
KVER=$(printf '%s' "$KREL" | cut -d'.' -f1,2)
AKVER=$(printf '%s' "$KREL" | grep -oE 'android[0-9]+' | head -n 1)

ui_print "- Kernel: $KVER (${AKVER:-custom})"
ui_print "- Rules: $VZM_CONFIG"

if driver_present; then
    if grep -q '^voidzmount ' /proc/modules 2>/dev/null; then
        ui_print "  [*] Active LKM detected; staging driver update..."
        load_ko_for_kernel "$KVER" "$AKVER"
        case $? in
            0) ui_print "  [+] New driver staged for next reboot." ;;
            2) ui_print "  [*] Keeping currently loaded LKM." ;;
            *) [ -f "$OLD_MODPATH/lkm/voidzmount.ko" ] && mkdir -p "$MODPATH/lkm" &&
               cp -f "$OLD_MODPATH/lkm/voidzmount.ko" "$MODPATH/lkm/voidzmount.ko" ;;
        esac
        rm -f "$MODPATH"/lkm/voidzmount-*.ko
    else
        ui_print "  [OK] Built-in kernel VFS driver detected."
        rm -rf "$MODPATH/lkm"
    fi
else
    ui_print "  [*] Built-in support absent; loading LKM..."
    if load_ko_for_kernel "$KVER" "$AKVER"; then
        :
    elif [ -f "$OLD_MODPATH/lkm/voidzmount.ko" ]; then
        ui_print "  [!] Restoring previous working LKM..."
        mkdir -p "$MODPATH/lkm"
        cp -f "$OLD_MODPATH/lkm/voidzmount.ko" "$MODPATH/lkm/voidzmount.ko"
        try_load_ko "$MODPATH/lkm/voidzmount.ko" || abort "! Kernel VFS driver missing or incompatible"
    else
        abort "! Kernel VFS driver missing or incompatible"
    fi
    rm -f "$MODPATH"/lkm/voidzmount-*.ko
fi

ui_print "- VoidZMount installation complete."
ui_print "- Edit $VZM_CONFIG and reload the driver to apply changes."
