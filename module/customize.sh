#!/system/bin/sh
ui_print " "
ui_print "======================================="
ui_print "              VoidZMount               "
ui_print "  Kernel VFS Redirection Metamodule    "
ui_print "======================================="
ui_print " "

ARCH_BIN="$ARCH"
LOADER_BIN="$ARCH_BIN"
[ "$ARCH_BIN" = "x64" ] && ARCH_BIN="x86_64"
[ "$LOADER_BIN" = "arm64" ] && LOADER_BIN="aarch64"

ui_print "- Device architecture: $ARCH_BIN"
[ "$ARCH_BIN" = "arm" ] && ui_print "  [!] armv7: no matching LKM is currently built"

if [ ! -f "$MODPATH/bin/vzm-helper-$ARCH_BIN" ]; then
    abort "! Unsupported architecture: $ARCH"
fi
mv -f "$MODPATH/bin/vzm-helper-$ARCH_BIN" "$MODPATH/bin/vzm-helper"
set_perm "$MODPATH/bin/vzm-helper" 0 0 0755

if [ -f "$MODPATH/bin/lkmloader-$LOADER_BIN" ]; then
    mkdir -p "$MODPATH/lkm"
    mv -f "$MODPATH/bin/lkmloader-$LOADER_BIN" "$MODPATH/lkm/lkmloader"
    set_perm "$MODPATH/lkm/lkmloader" 0 0 0755
fi
rm -f "$MODPATH"/bin/vzm-helper-* "$MODPATH"/bin/lkmloader-*

VZM_DATA="/data/adb/voidzmount"
VZM_CONFIG="$VZM_DATA/config/rules.conf"
mkdir -p "$VZM_DATA/config"
if [ ! -f "$VZM_CONFIG" ]; then
    cp -f "$MODPATH/config/rules.conf" "$VZM_CONFIG"
fi
set_perm "$VZM_DATA/config" 0 0 0755
set_perm "$VZM_CONFIG" 0 0 0644
rm -f "$VZM_DATA/.booting"

if [ "$KSU" = "true" ] || command -v ksud >/dev/null 2>&1 || [ -x /data/adb/ksu/bin/ksud ]; then
    ROOT_IMP=ksu
    ui_print "- Root implementation: KernelSU"
elif [ "$APATCH" = "true" ] || command -v apd >/dev/null 2>&1 || [ -x /data/adb/ap/bin/apd ]; then
    ROOT_IMP=ap
    ui_print "- Root implementation: APatch"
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

try_load_ko() {
    local ko="$1" out root_cmd=""

    if [ -n "$KSUD" ] && "$KSUD" -h 2>&1 | grep -qE '(^|[[:space:]])insmod([[:space:]]|$)'; then
        root_cmd="$KSUD"
    elif [ -n "$APD" ] && "$APD" -h 2>&1 | grep -qE '(^|[[:space:]])insmod([[:space:]]|$)'; then
        root_cmd="$APD"
    fi

    if [ -n "$root_cmd" ]; then
        out=$("$root_cmd" insmod "$ko" 2>&1)
        "$MODPATH/bin/vzm-helper" --probe >/dev/null 2>&1 && return 0
        case "$out" in *[Ff]"ile exists"*) return 0 ;; esac
        ui_print "  [!] $root_cmd insmod failed: $(echo "$out" | head -n 1)"
        rmmod voidzmount 2>/dev/null
    fi

    if [ -x "$MODPATH/lkm/lkmloader" ]; then
        out=$("$MODPATH/lkm/lkmloader" "$ko" 2>&1)
        "$MODPATH/bin/vzm-helper" --probe >/dev/null 2>&1 && return 0
        case "$out" in *[Ff]"ile exists"*) return 0 ;; esac
        ui_print "  [!] lkmloader failed: $(echo "$out" | head -n 1)"
    fi
    return 1
}

load_ko_for_kernel() {
    local kver="$1" akver="$2"
    local exact="$MODPATH/lkm/voidzmount-${akver}-${kver}.ko"
    local mod found=0

    if [ -n "$akver" ] && [ -f "$exact" ]; then
        found=1
        ui_print "  [*] Trying: ${exact##*/}"
        if try_load_ko "$exact"; then
            mv -f "$exact" "$MODPATH/lkm/voidzmount.ko"
            return 0
        fi
    fi

    for mod in "$MODPATH"/lkm/voidzmount*-"${kver}".ko; do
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

API_RESPONDS=false
LKM_RUNNING=false
BUILTIN=false

if "$MODPATH/bin/vzm-helper" --probe >/dev/null 2>&1; then
    API_RESPONDS=true
fi

if grep -q '^voidzmount ' /proc/modules 2>/dev/null; then
    LKM_RUNNING=true
elif [ "$API_RESPONDS" = true ]; then
    BUILTIN=true
fi

if [ "$BUILTIN" = true ]; then
    ui_print "  [OK] VoidZMount is built into the kernel."
    rm -rf "$MODPATH/lkm"

elif [ "$LKM_RUNNING" = true ]; then
    ui_print "  [*] Active LKM detected; staging driver update..."
    # A loaded module cannot be re-verified ("File exists"), so keep the
    # running driver as a boot-time fallback.
    if [ -f "$OLD_MODPATH/lkm/voidzmount.ko" ]; then
        mkdir -p "$MODPATH/lkm"
        cp -f "$OLD_MODPATH/lkm/voidzmount.ko" "$MODPATH/lkm/voidzmount-prev.ko"
    fi

    load_ko_for_kernel "$KVER" "$AKVER"
    KO_RC=$?
    case $KO_RC in
        0) ui_print "  [+] New driver staged for next reboot." ;;
        *) ui_print "  [*] Keeping installed driver for next boot."
           [ -f "$OLD_MODPATH/lkm/voidzmount.ko" ] &&
               cp -f "$OLD_MODPATH/lkm/voidzmount.ko" "$MODPATH/lkm/voidzmount.ko" ;;
    esac

    rm -f "$MODPATH"/lkm/voidzmount-android*.ko
    [ -f "$MODPATH/lkm/voidzmount.ko" ] ||
        mv -f "$MODPATH/lkm/voidzmount-prev.ko" "$MODPATH/lkm/voidzmount.ko" 2>/dev/null
    [ -f "$MODPATH/lkm/voidzmount.ko" ] || abort "! Kernel VFS driver missing or incompatible"
    [ -f "$MODPATH/lkm/voidzmount-prev.ko" ] &&
        ui_print "  [*] Previous driver kept as boot fallback."
    if [ "$API_RESPONDS" != true ] && [ "$KO_RC" != 0 ]; then
        abort "! Existing driver lacks the rule API and no new driver was staged"
    fi

else
    ui_print "  [*] No responsive driver; loading LKM..."
    load_ko_for_kernel "$KVER" "$AKVER"
    KO_RC=$?

    if [ "$KO_RC" != 0 ] && [ -f "$OLD_MODPATH/lkm/voidzmount.ko" ]; then
        ui_print "  [!] New driver failed; restoring previous driver..."
        mkdir -p "$MODPATH/lkm"
        cp -f "$OLD_MODPATH/lkm/voidzmount.ko" "$MODPATH/lkm/voidzmount.ko"
        try_load_ko "$MODPATH/lkm/voidzmount.ko" ||
            abort "! Kernel VFS driver missing or incompatible"
    elif [ "$KO_RC" != 0 ]; then
        abort "! Kernel VFS driver missing or incompatible"
    fi

    rm -f "$MODPATH"/lkm/voidzmount-android*.ko
fi

if [ "$BUILTIN" != true ] && ! "$MODPATH/bin/vzm-helper" --probe >/dev/null 2>&1 &&
        [ "$LKM_RUNNING" = true ]; then
    ui_print "  [*] Driver API activates after reboot."
fi

# Remove only legacy CLI links owned by VoidZMount during upgrades.
for cli_link in /data/adb/ksu/bin/nm /data/adb/ap/bin/nm; do
    if [ -L "$cli_link" ] && [ "$(readlink "$cli_link")" = "/data/adb/modules/voidzmount/bin/nm" ]; then
        rm -f "$cli_link"
    fi
done

ui_print "- VoidZMount installation complete."
ui_print "- Edit $VZM_CONFIG, then reboot to apply changes."
