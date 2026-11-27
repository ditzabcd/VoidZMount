#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

EXCLUSION_LIST="$VZM_DATA/exclusions.list"
ISOLATED_FLAG="$VZM_DATA/.block_isolated_uids"

[ -x "$VZM_BIN" ] || exit 0
[ -f "$VZM_DATA/disable" ] && exit 0

if [ -s "$EXCLUSION_LIST" ]; then
    uids=""
    while IFS= read -r line || [ -n "$line" ]; do
        line="${line%%#*}"
        line="${line//[[:space:]]/}"
        case "$line" in
            ""|*[!0-9]*) continue ;;
            *) uids="${uids:+$uids }$line" ;;
        esac
    done < "$EXCLUSION_LIST"

    if [ -n "$uids" ]; then
        set -f
        # shellcheck disable=SC2086
        "$VZM_BIN" uid add $uids >/dev/null 2>&1 || klogerr "failed to apply excluded UIDs"
        set +f
    fi
fi

if [ -f "$ISOLATED_FLAG" ]; then
    "$VZM_BIN" uid block_isolated on >/dev/null 2>&1 || klogerr "failed to enable isolated UID blocking"
fi

exit 0