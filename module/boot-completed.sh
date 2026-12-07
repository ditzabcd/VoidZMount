#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

rm -f "$BOOT_SEMAPHORE"
exit 0