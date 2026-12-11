# VoidZMount internal boot helper

Ported from NoMount (`userspace/src/nm.c`, `nm.h`), Copyright (C) maxsteeel,
https://github.com/maxsteeel/nomount. Licensed under GPL-3.0, matching the
repository LICENSE. Modified by ditzz/karr in December 2026: remove the public
CLI, rule/UID controls, catalog/JSON output and unload support. The original
NoMount partition walker, marker/symlink semantics and batched keyring transport
are retained in `src/helper.c` and `src/helper.h`.

`bin/vzm-helper` is private to the installer and boot scripts. It supports only
`--inject <module-path>`, a silent `--probe` and `--try-lock`. It has no public
CLI, PATH symlink, daemon or polling loop. The kernel ABI and VFS core are
unchanged; user rules still come from `rules.conf`.

CI ships both GPL license texts and notices with the module; complete source
stays on GitHub, and SOURCE.txt records the exact commit used for the build.
The kernel retains GPL-2.0; this userspace derivative remains GPL-3.0.
