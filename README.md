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
- **Kernel:** Linux 5.10, 5.15, 6.1, 6.6, 6.12, or 6.18. Android GKI
  artifacts target `arm64` and `x86_64`.
- **Matching kernel:** The LKM must match the running kernel's KMI and
  vermagic. Custom and vendor kernels may require an in-tree build.

Version-dependent kernel APIs are isolated in `kernel/src/vzm_compat.h`;
kernels older than 5.10 are rejected at compile time.

### Build

- `build-lkm.yml` builds `voidzmount.ko` for the six KMIs on `arm64` and
  `x86_64`.
- `build.yml` packages the module scripts, default configuration, and the
  `lkmloader` helper.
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

Verified locally by compiling and linking the module against official
kernel.org source, `x86_64_defconfig`, host GCC, for each version.

| Target | Status |
|--------|--------|
| Vanilla x86_64: 5.10, 5.15, 6.1, 6.6, 6.12, 6.18 | **PASS** (compile + link) |
| Android GKI 5.10 / 5.15 / 6.1 / 6.6 / 6.12 / 6.18, arm64 | **NOT VERIFIED** |
| Android GKI, x86_64 | **NOT VERIFIED** |
| ARM64 cross-build | **NOT VERIFIED** |
| Vermagic / symbol CRC / MODVERSIONS | **NOT VERIFIED** |
| Runtime VFS behavior on Android | **NOT VERIFIED** |

Local builds used `KBUILD_MODPOST_WARN=1` because `modules_prepare` trees have
no `Module.symvers`; compilation is real, but exported-symbol resolution was not
checked. Static inspection of GKI source shows the required VFS and MM symbols
are exported, but this is not a substitute for a DDK build or a device test.

**No Android GKI or ARM64 build has been produced or run in this repository's
local verification.** The `build-lkm.yml` matrix is the intended validation
path and has not been confirmed end-to-end here.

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
provenance with that work. VoidZMount maintains its own identity and direction;
all third-party code remains subject to its own copyright notices and license
terms.
