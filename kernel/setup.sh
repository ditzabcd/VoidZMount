#!/bin/sh
set -eu

GKI_ROOT=$(pwd)

usage() {
    echo "Usage: $0 [--local <src_dir> | --cleanup]"
    echo "  --local <src_dir>: Link local VoidZMount/kernel/src into kernel tree"
    echo "  --cleanup:         Remove VoidZMount symlink, Makefile, and Kconfig entries"
}

init_vars() {
    if [ -d "$GKI_ROOT/fs" ]; then
        FS_DIR="$GKI_ROOT/fs"
    elif [ -d "$GKI_ROOT/common/fs" ]; then
        FS_DIR="$GKI_ROOT/common/fs"
    else
        echo '[ERROR] "fs/" directory not found. Run from the root of your kernel source tree.'
        exit 127
    fi

    FS_MAKEFILE="$FS_DIR/Makefile"
    FS_KCONFIG="$FS_DIR/Kconfig"
}

perform_cleanup() {
    echo "[+] Cleaning up VoidZMount..."
    [ -L "$FS_DIR/voidzmount" ] && rm -f "$FS_DIR/voidzmount" && echo "[-] Symlink removed."
    if grep -q "voidzmount" "$FS_MAKEFILE"; then
        sed -i '/voidzmount/d' "$FS_MAKEFILE"
        echo "[-] fs/Makefile reverted."
    fi
    if grep -q 'fs/voidzmount/Kconfig' "$FS_KCONFIG"; then
        sed -i '/fs\/voidzmount\/Kconfig/d' "$FS_KCONFIG"
        echo "[-] fs/Kconfig reverted."
    fi
    echo "[+] Cleanup complete."
}

setup_local() {
    SRC_DIR=$(realpath "$1")
    if [ ! -f "$SRC_DIR/voidzmount.c" ]; then
        echo "[ERROR] voidzmount.c not found in: $SRC_DIR"
        exit 1
    fi

    ln -sfn "$(realpath --relative-to="$FS_DIR" "$SRC_DIR")" "$FS_DIR/voidzmount"
    echo "[+] Linked $FS_DIR/voidzmount -> $SRC_DIR"

    if ! grep -q "CONFIG_VOIDZMOUNT" "$FS_MAKEFILE"; then
        printf '\nobj-$(CONFIG_VOIDZMOUNT) += voidzmount/\n' >> "$FS_MAKEFILE"
        echo "[+] Updated fs/Makefile"
    fi

    if ! grep -q 'source "fs/voidzmount/Kconfig"' "$FS_KCONFIG"; then
        awk '
            /^endmenu/ { last_match = NR }
            { lines[NR] = $0 }
            END {
                for (i = 1; i <= NR; i++) {
                    if (i == last_match) print "source \"fs/voidzmount/Kconfig\""
                    print lines[i]
                }
            }
        ' "$FS_KCONFIG" > "$FS_KCONFIG.tmp" && mv -f "$FS_KCONFIG.tmp" "$FS_KCONFIG"
        echo "[+] Updated fs/Kconfig"
    fi

    echo "[+] VoidZMount kernel integration complete."
}

case "${1:-}" in
    -h|--help|"")
        usage
        ;;
    --cleanup)
        init_vars
        perform_cleanup
        ;;
    --local)
        [ -n "${2:-}" ] || { usage; exit 1; }
        init_vars
        setup_local "$2"
        ;;
    *)
        usage
        exit 1
        ;;
esac