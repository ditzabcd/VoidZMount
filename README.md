# VoidZMount

Kernel-level VFS path redirection for KernelSU and APatch.

VoidZMount redirects file and directory paths, and injects virtual files and
directories, inside the Linux kernel VFS layer. It does not use OverlayFS,
bind mounts, or mount namespaces.

> **Experimental.** The driver hooks live VFS operations. It is not
> production-ready and has not been validated at runtime on Android.

---

## Architecture

VoidZMount is a KernelSU metamodule built on the NoMount VFS engine. It runs
entirely in kernel space, except for a one-shot boot helper that injects the
installed modules.

1. **Kernel module.** The LKM is loaded during `post-fs-data` by the matching
   KMI driver. It registers a rule endpoint and applies the optional static
   rules from `/data/adb/voidzmount/config/rules.conf`.
2. **Metamodule injection.** `metamount.sh` runs after `post-fs-data`. It scans
   `/data/adb/modules`, skips disabled/removed/`skip_mount` modules, and asks
   the private `bin/vzm-helper` to translate each module tree into VFS redirect
   rules (including `.replace`/`.remove` and symlink semantics). No filesystem
   is mounted.
3. **VFS hooking.** For each filesystem that backs a rule, VoidZMount replaces
   the relevant superblock, inode, file, dentry, and xattr operations with
   proxying implementations.
4. **Virtual inodes.** Virtual paths are indexed in a kernel hash table and
   represented by virtual inodes (`iget5_locked` plus `struct nm_inode_info`).
   Lookups, readdir, open, read, write, mmap, and xattr operations are forwarded
   to the backing object.
5. **RCU and UID matching.** Rule lookups are lock-free under RCU. A bloom
   filter rejects non-matching UIDs before the sorted UID table is scanned.

### How redirection works

A `redirect` rule maps a virtual path to a real backing path for a set of UIDs.
When a process in that set resolves the virtual path, the driver returns the
backing inode instead. The mount table is untouched, so the redirection is
invisible to mount-based tooling and does not leak across mount namespaces.

### Virtual entries

| Kind | Behavior |
|------|----------|
| Redirect | Virtual path resolves to an existing backing file or directory. |
| Opaque redirect | Like redirect, but readdir hides the original directory contents. |
| Whiteout | Virtual path appears to a matching UID as if it does not exist. |
| Virtual directory | Synthetic, empty directory with no backing path. |

---

## Configuration (`rules.conf`)

One directive per line. `#` starts a comment only at the beginning of a line or
after whitespace, so paths may contain `#`.

```
uid <number>                          extra UID that bypasses redirection
block_isolated <0|1>                  block isolated app UIDs (90000-99999)
redirect <uid> <virtual> <real> [opaque]
whiteout <uid> <virtual>
virtual-dir <uid> <virtual>
```

`<uid>` accepts `global`, a single UID, an inclusive range (`10000-19999`), or a
range with a deny-list subset (`10000-19999!15000-15999`).

```
uid 2000
block_isolated 0
redirect global /system/bin/example /data/adb/modules/example/system/bin/example
redirect 10000-19999 /system/etc/example.conf /data/adb/voidzmount/files/example.conf
whiteout 10100 /system/app/Example
virtual-dir global /system/vendor/voidzmount-empty
```

Rules are applied in file order. The whole file is validated before any rule is
applied: a malformed line, invalid UID range, or missing backing path rejects
the configuration and the driver fails to load, rather than applying partial
state. Paths must be absolute, must not contain whitespace, and the file is
limited to 64 KiB.

An alternate path can be passed as a module parameter:

```sh
insmod voidzmount.ko config=/path/to/rules.conf
```

### Applying changes

The driver and module injection run at boot. Edit `rules.conf`, install or
remove modules, then reboot; there is no daemon, polling loop, or runtime
reload. `post-fs-data.sh` loads the driver and `metamount.sh` performs module
injection; `boot-completed.sh` clears the bootloop guard.

---

## Features

- Mountless path redirection with no OverlayFS, bind mount, or mount namespace.
- Backed redirects, opaque directories, whiteouts, and synthetic directories.
- Global, per-UID, UID-range, and deny-list-subset rules.
- Optional blocking of isolated app UIDs (`90000-99999`).
- Static, atomic configuration with no runtime daemon.
- KernelSU metamodule packaging with boot-time module injection; APatch via an
  unverified boot adapter.
- Buildable as a GKI loadable module or in-tree with `CONFIG_VOIDZMOUNT=y`.
  In-tree builds run before `/data` is mounted and therefore start with an
  empty ruleset; use the loadable module for rule-based redirection.

---

## Requirements

- **Root manager:** KernelSU (as the active metamodule) or APatch.
  KernelSU allows only one metamodule: remove another metamodule such as
  `meta-overlayfs` before installing VoidZMount, because VoidZMount itself
  injects module trees through VFS redirection.
- **Kernel:** Android GKI `arm64` (armv8-a), Linux 5.10, 5.15, 6.1, 6.6,
  6.12, or 6.18.
- **Matching kernel:** The LKM must match the running kernel's KMI and
  vermagic. Custom and vendor kernels may require an in-tree build.

`armv7-a` is a secondary target. The 32-bit `lkmloader` is built, but no
armv7 kernel module is produced: Android GKI has no 32-bit KMI. Running the
driver on an armv7 kernel is **NOT VERIFIED**.

Version-dependent kernel APIs are isolated in the compatibility block of
`kernel/src/voidzmount.h` and `kernel/src/Makefile`; kernels older than 5.10
are rejected at compile time. The xattr ABI is selected by probing the actual
`include/linux/xattr.h`.

### Build

- `build-lkm.yml` builds `voidzmount.ko` for the eight Android GKI KMIs on
  `arm64`.
- `build.yml` packages the module scripts, default configuration, and the
  `lkmloader` and private `vzm-helper` binaries (`arm64`, `arm`). Public CLI
  commands and PATH symlinks are not installed.
- In-tree: run `kernel/setup.sh --local <repo>/kernel/src` from a kernel tree
  and enable `CONFIG_VOIDZMOUNT`.

Successful `master` builds publish a public GitHub Release and mark it as the
latest release. Telegram sends the release download link and the commit
changelog since the previous successful build on the same branch. Version-bump
commits use the `vX.Y.Z` tag; other master builds use `build-<count>-<hash>`.
Development and manual builds stay workflow artifacts, whose downloads require
a GitHub login and expire with artifact retention. The generated changelog is
included in the ZIP and in the release notes.

---

## Installation

1. Download the latest GitHub release ZIP.
2. Flash it in KernelSU Manager or APatch Manager.
3. Edit `/data/adb/voidzmount/config/rules.conf`, then reboot.

The installer selects a driver for the detected kernel and architecture, tries
`ksud insmod`, `apd insmod`, then `lkmloader`, and aborts if the selected driver
cannot be loaded. An existing configuration is never overwritten.

When upgrading from the older runtime-CLI build, move rules and UIDs previously
set with `vzm` into `rules.conf`. The old `exclusions.list`,
`.block_isolated_uids`, and `service.sh` are no longer read.

### Uninstall

Remove the module from KernelSU Manager or APatch Manager. `uninstall.sh` then
deletes `/data/adb/voidzmount` and any legacy `nm` symlinks owned by VoidZMount.
The module does not persist anything else outside its own directory.

---

## Compatibility

Built by GitHub Actions with the Android GKI DDK (`ghcr.io/ylarod/ddk-min`),
per KMI, `arm64`, using LLVM and the DDK kernel tree. The table reflects the
successful CI run for commit `78a5f68` (all jobs passed).

| Target | Status |
|--------|--------|
| GKI `android12-5.10` arm64 | **PASS** (DDK build + modpost) |
| GKI `android13-5.10` arm64 | **PASS** (DDK build + modpost) |
| GKI `android13-5.15` arm64 | **PASS** (DDK build + modpost) |
| GKI `android14-5.15` arm64 | **PASS** (DDK build + modpost) |
| GKI `android14-6.1` arm64 | **PASS** (DDK build + modpost) |
| GKI `android15-6.6` arm64 | **PASS** (DDK build + modpost) |
| GKI `android16-6.12` arm64 | **PASS** (DDK build + modpost) |
| GKI `android17-6.18` arm64 | **PASS** (DDK build + modpost) |
| armv7-a kernel module | **NOT VERIFIED / not produced** |
| Runtime VFS behavior on Android | **NOT VERIFIED** |
| Device install, boot, and uninstall | **NOT VERIFIED** |

Successful modpost means the DDK kernel tree resolved the required exported
symbols for each KMI. It does not prove runtime behavior, vermagic on a
specific device build, or vendor-kernel compatibility.

---

## Risks and limitations

- **Boot risk.** The driver loads during `post-fs-data`. A crash or hang in a
  VFS hook can prevent boot. Keep recovery access and a backup before testing.
- **No runtime test suite.** VFS operations, locking, RCU, and inode lifecycle
  have not been exercised on a device.
- **Symbol and KMI risk.** A GKI build can fail or refuse to load if the kernel
  does not export a required symbol or if vermagic does not match.
- **Hot-unplug is unsafe.** Do not unload the LKM while rules are active.
- **Not hidden.** VoidZMount does not attempt to conceal its hooks.
- **Partial proxying.** Only implemented VFS operations are proxied; unusual
  operations may fall back to native behavior or return an error.
- **Cross-superblock backing.** Proxied reads, writes, and mmap use the backing
  inode's page cache but the visible mount for VFS freeze accounting. On
  Linux 5.10, avoid freezing the backing filesystem while rules are active.
- **In-tree boot ordering.** An in-tree build initializes before `/data` is
  mounted and cannot read the default config path. Use the `config=` parameter
  with an early-mounted file, or use the LKM.
- **Static configuration plus boot-time injection.** Rules are read once when
  the driver loads, and `metamount.sh` adds module rules once after
  `post-fs-data`. There is no live reload after boot, no daemon, and no
  background polling.

## License and attribution

Licensed under the [GNU General Public License v3.0](LICENSE).

VoidZMount is maintained by ditzz/karr.

### Acknowledgments

Special thanks to the developers and contributors of
[NoMount](https://github.com/maxsteeel/nomount). The VoidZMount kernel engine
(`kernel/src/voidzmount.c` and `kernel/src/voidzmount.h`) is adapted from
NoMount's GPL-2.0 `nomount.c`/`nomount.h`: the VFS core and the keyring payload
protocol are reused so the boot helper can translate module trees into rules,
while VoidZMount adds its own static configuration file and module lifecycle.
The derived userspace helper (`userspace/src`) is also ported from NoMount. It
is not a clean-room implementation.

The derived kernel files retain NoMount's copyright and attribution and remain
subject to GPL-2.0. The project-level LICENSE is GPL-3.0; see the SPDX headers
in the kernel sources.

CI packages both license texts and notices with the binary module. Complete
source stays on GitHub, and `SOURCE.txt` records the exact commit used for the
build. Removing public commands does not remove GPL obligations or NoMount
attribution.

VoidZMount maintains its own identity and direction; all third-party code
remains subject to its own copyright notices and license terms.
