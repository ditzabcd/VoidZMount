#!/system/bin/sh
rm -rf /data/adb/voidzmount 2>/dev/null || true
for cli_link in /data/adb/ksu/bin/nm /data/adb/ap/bin/nm; do
    if [ -L "$cli_link" ] && [ "$(readlink "$cli_link")" = "/data/adb/modules/voidzmount/bin/nm" ]; then
        rm -f "$cli_link"
    fi
done
