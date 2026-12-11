# VoidZMount userspace rule helper

Ported from NoMount (`userspace/src/nm.c`, `nm.h`), Copyright (C) maxsteeel,
https://github.com/maxsteeel/nomount. Licensed under GPL-3.0, matching the
repository LICENSE. Used only by `metamount.sh`/`post-fs-data.sh` at boot to
inject KernelSU/APatch module trees into the VFS engine; it is not a daemon.
