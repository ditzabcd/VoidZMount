#!/system/bin/sh
ui_print " "
ui_print "======================================="
ui_print "              VoidZMount               "
ui_print "  Lightweight Kernel VFS Metamodule    "
ui_print "======================================="
ui_print " "

ARCH_BIN="$ARCH"
[ "$ARCH_BIN" = "x64" ] && ARCH_BIN="x86_64"
ui_print "- Architecture: $ARCH_BIN"

if [ "$KSU" = "true" ] || command -v ksud >/dev/null 2>&1 || [ -x /data/adb/ksu/bin/ksud ]; then
    ROOT_IMP=ksu
    ui_print "- Root manager: KernelSU"
elif [ "$APATCH" = "true" ] || command -v apd >/dev/null 2>&1 || [ -x /data/adb/ap/bin/apd ]; then
    ROOT_IMP=ap
    ui_print "- Root manager: APatch"
else
    abort "! Unsupported root environment"
fi

if [ ! -f "$MODPATH/bin/vzm-$ARCH_BIN" ]; then
    abort "! Unsupported architecture: $ARCH_BIN"
fi

mv -f "$MODPATH/bin/vzm-$ARCH_BIN" "$MODPATH/bin/vzm"
set_perm "$MODPATH/bin/vzm" 0 0 0755

if [ -f "$MODPATH/bin/lkmloader-$ARCH_BIN" ]; then
    mkdir -p "$MODPATH/lkm"
    mv -f "$MODPATH/bin/lkmloader-$ARCH_BIN" "$MODPATH/lkm/lkmloader"
    set_perm "$MODPATH/lkm/lkmloader" 0 0 0755
fi
rm -rf "$MODPATH"/bin/vzm-* "$MODPATH"/bin/lkmloader-*

try_load_ko() {
    local ko="$1" out=""
    if command -v ksud >/dev/null 2>&1; then
        out=$(ksud insmod "$ko" 2>&1)
        case "$out" in *[Ff]"ile exists"*) return 0 ;; esac
        "$MODPATH/bin/vzm" version >/dev/null 2>&1 && return 0
    elif command -v apd >/dev/null 2>&1; then
        out=$(apd insmod "$ko" 2>&1)
        case "$out" in *[Ff]"ile exists"*) return 0 ;; esac
        "$MODPATH/bin/vzm" version >/dev/null 2>&1 && return 0
    fi

    if [ -x "$MODPATH/lkm/lkmloader" ]; then
        out=$("$MODPATH/lkm/lkmloader" "$ko" 2>&1)
        case "$out" in *[Ff]"ile exists"*) return 0 ;; esac
        "$MODPATH/bin/vzm" version >/dev/null 2>&1 && return 0
    fi

    [ -n "$out" ] && ui_print "  [!] Driver load output: $out"
    return 1
}

load_ko_for_kernel() {
    local kver="$1" akver="$2" arch_sfx="$3"
    local exact="$MODPATH/lkm/voidzmount-${akver}-${kver}${arch_sfx}.ko"
    local found=0 mod

    if [ -n "$akver" ] && [ -f "$exact" ]; then
        found=1
        ui_print "  [*] Trying: ${exact##*/}"
        if try_load_ko "$exact"; then
            mv -f "$exact" "$MODPATH/lkm/voidzmount.ko"
            return 0
        fi
    fi

    for mod in "$MODPATH"/lkm/voidzmount*-"${kver}${arch_sfx}.ko"; do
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
ARCH_SFX=""
[ "$ARCH_BIN" = "x86_64" ] && ARCH_SFX="-x86_64"

ui_print "- Kernel: $KVER (${AKVER:-custom})"

API_RESPONDS=false
LKM_RUNNING=false
BUILTIN=false
STAGED_FOR_REBOOT=false
LOADED_FRESH=false

if "$MODPATH/bin/vzm" version >/dev/null 2>&1 || { [ -x "$OLD_MODPATH/bin/vzm" ] && "$OLD_MODPATH/bin/vzm" version >/dev/null 2>&1; }; then
    API_RESPONDS=true
    if grep -q '^voidzmount ' /proc/modules 2>/dev/null; then
        LKM_RUNNING=true
    else
        BUILTIN=true
    fi
fi

if [ "$BUILTIN" = true ]; then
    ui_print "  [OK] Built-in kernel VFS driver detected."
    rm -rf "$MODPATH/lkm"
elif [ "$LKM_RUNNING" = true ]; then
    ui_print "  [*] Active LKM detected; staging driver update..."
    load_ko_for_kernel "$KVER" "$AKVER" "$ARCH_SFX"
    KO_RC=$?
    if [ "$KO_RC" -eq 0 ]; then
        STAGED_FOR_REBOOT=true
        ui_print "  [+] New driver staged for next reboot."
    elif [ "$KO_RC" -eq 2 ]; then
        ui_print "  [*] Keeping currently loaded LKM."
    elif [ -f "$OLD_MODPATH/lkm/voidzmount.ko" ]; then
        mkdir -p "$MODPATH/lkm"
        cp -f "$OLD_MODPATH/lkm/voidzmount.ko" "$MODPATH/lkm/voidzmount.ko"
    fi
    rm -f "$MODPATH"/lkm/voidzmount-*.ko
else
    ui_print "  [*] Built-in support absent; loading LKM..."
    if load_ko_for_kernel "$KVER" "$AKVER" "$ARCH_SFX"; then
        LOADED_FRESH=true
    elif [ -f "$OLD_MODPATH/lkm/voidzmount.ko" ]; then
        ui_print "  [!] Restoring previous working LKM..."
        mkdir -p "$MODPATH/lkm"
        cp -f "$OLD_MODPATH/lkm/voidzmount.ko" "$MODPATH/lkm/voidzmount.ko"
        try_load_ko "$MODPATH/lkm/voidzmount.ko" && LOADED_FRESH=true
    fi
    rm -f "$MODPATH"/lkm/voidzmount-*.ko

    if [ "$LOADED_FRESH" = false ]; then
        abort "! Kernel VFS driver missing or incompatible"
    fi
fi

VZM_REQUIRED_VER=23
VZM_CURRENT_VER=$("$MODPATH/bin/vzm" version 2>/dev/null | grep -oE '^[0-9]+' | head -n 1)
VZM_CURRENT_VER=${VZM_CURRENT_VER:-0}

if [ "$VZM_CURRENT_VER" -lt "$VZM_REQUIRED_VER" ]; then
    if [ "$STAGED_FOR_REBOOT" = true ]; then
        ui_print "  [!] Active driver v${VZM_CURRENT_VER} < v${VZM_REQUIRED_VER}; reboot required."
    else
        abort "! Kernel driver v${VZM_CURRENT_VER} incompatible (v${VZM_REQUIRED_VER}+ required)"
    fi
fi

VZM_DATA="/data/adb/voidzmount"
mkdir -p "$VZM_DATA"
rm -f "$VZM_DATA/.booting"

mkdir -p "/data/adb/$ROOT_IMP/bin"
ln -sf "/data/adb/modules/voidzmount/bin/vzm" "/data/adb/$ROOT_IMP/bin/vzm" && ui_print "- CLI symlinked to /data/adb/$ROOT_IMP/bin/vzm"
ui_print "- VoidZMount installation complete."