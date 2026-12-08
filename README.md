# VoidZMount

Kernel-level VFS path redirection for KernelSU and APatch.

VoidZMount redirects file and directory paths, and injects virtual files and
directories, inside the Linux kernel VFS layer. It does not use OverlayFS,
bind mounts, or mount namespaces.

> **Experimental.** The driver hooks live VFS operations. It is not
> production-ready and has not been validated at runtime on Android.

---

## Architecture

VoidZMount runs entirely in kernel space and is configured statically.

1. **Static configuration.** Rules are read once from
   `/data/adb/voidzmount/config/rules.conf` during driver initialization. There
   is no daemon, polling loop, runtime control interface, or userspace CLI.
2. **VFS hooking.** For each filesystem that backs a rule, VoidZMount replaces
   the relevant superblock, inode, file, dentry, and xattr operations with
   proxying implementations. No filesystem is mounted.
3. **Virtual inodes.** Virtual paths are indexed in a kernel hash table and
   represented by virtual inodes (`iget5_locked` plus `struct vzm_inode_info`).
   Lookups, readdir, open, read, write, mmap, and xattr operations are forwarded
   to the backing object.
4. **RCU and UID matching.** Rule lookups are lock-free under RCU. A bloom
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

Configuration is static by design. Edit the file, then reload the driver:

```sh
rmmod voidzmount
insmod /data/adb/modules/voidzmount/lkm/voidzmount.ko
```

`post-fs-data.sh` reloads the driver on every boot.

---

## Features

- Mountless path redirection with no OverlayFS, bind mount, or mount namespace.
- Backed redirects, opaque directories, whiteouts, and synthetic directories.
- Global, per-UID, UID-range, and deny-list-subset rules.
- Optional blocking of isolated app UIDs (`90000-99999`).
- Static, atomic configuration with no runtime daemon.
- KernelSU metamodule packaging with hot-install support, plus APatch support.
- Buildable as a GKI loadable module or in-tree with `CONFIG_VOIDZMOUNT=y`.

---

## Requirements

- **Root manager:** KernelSU with metamodule support, or APatch.
- **Kernel:** Android GKI `arm64` (armv8-a), Linux 5.10, 5.15, 6.1, 6.6,
  6.12, or 6.18.
- **Matching kernel:** The LKM must match the running kernel's KMI and
  vermagic. Custom and vendor kernels may require an in-tree build.

`armv7-a` is a secondary target. The 32-bit `lkmloader` is built, but no
armv7 kernel module is produced: Android GKI has no 32-bit KMI. Running the
driver on an armv7 kernel is **NOT VERIFIED**.

Version-dependent kernel APIs are isolated in `kernel/src/vzm_compat.h` and
`kernel/src/Makefile`; kernels older than 5.10 are rejected at compile time.
The xattr ABI is selected by probing the actual `include/linux/xattr.h`.

### Build

- `build-lkm.yml` builds `voidzmount.ko` for the eight Android GKI KMIs on
  `arm64`.
- `build.yml` packages the module scripts, default configuration, and the
  `lkmloader` helpers (`aarch64`, `arm`).
- In-tree: run `kernel/setup.sh --local <repo>/kernel/src` from a kernel tree
  and enable `CONFIG_VOIDZMOUNT`.

---

## Installation

1. Download a release ZIP or CI artifact.
2. Flash it in KernelSU Manager or APatch Manager.
3. Edit `/data/adb/voidzmount/config/rules.conf`, then reboot.

The installer selects a driver for the detected kernel and architecture, tries
`ksud insmod`, `apd insmod`, then `lkmloader`, and restores the previous working
driver if a new one fails. An existing configuration is never overwritten.

When upgrading from the older runtime-CLI build, move rules and UIDs previously
set with `vzm` into `rules.conf`. The old `exclusions.list`,
`.block_isolated_uids`, and `service.sh` are no longer read.

### Uninstall

Remove the module from KernelSU Manager or APatch Manager. `uninstall.sh` then
deletes `/data/adb/voidzmount` and the legacy `vzm` helper paths. The module does
not persist anything else outside its own directory.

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
- **In-tree boot ordering.** An in-tree build initializes before `/data` is
  mounted and cannot read the default config path. Use the `config=` parameter
  with an early-mounted file, or use the LKM.
- **Static configuration only.** No live reload, runtime API, or rule
  auto-discovery.

## License and attribution

Licensed under the [GNU General Public License v3.0](LICENSE).

VoidZMount is maintained by ditzz/karr.

### Acknowledgments

Special thanks to the developers and contributors of
[NoMount](https://github.com/maxsteeel/nomount). NoMount was consulted during
research into mountless VFS approaches, and the VoidZMount kernel engine shares
provenance with that work.

`kernel/src/voidzmount.c` and `kernel/src/voidzmount.h` are derived from
NoMount's GPL-2.0 kernel sources and retain that attribution. They are not a
clean-room implementation. The project-level LICENSE is GPL-3.0; the derived
kernel files remain subject to their original GPL-2.0 terms.

VoidZMount maintains its own identity and direction; all third-party code
remains subject to its own copyright notices and license terms.
