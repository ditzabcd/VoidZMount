# VoidZMount

Kernel-level VFS path redirection for KernelSU, with an APatch adapter that is
present but not yet verified.

VoidZMount makes files and directories appear at different paths without using
OverlayFS, bind mounts, or mount namespaces. It is a KernelSU **metamodule**:
installed kernel modules are translated into VFS redirect rules at boot, so
their files become visible without mounting anything.

> **Status: experimental.** The VFS engine hooks live kernel operations and can
> affect boot. Basic module mounting has been confirmed on one physical Android
> arm64 device, but the full VFS operation matrix, every KMI, vendor kernels,
> and APatch remain unverified. Keep recovery access available before testing.

---

## Contents

- [What it does](#what-it-does)
- [Features](#features)
- [How it works](#how-it-works)
- [Requirements](#requirements)
- [Installation](#installation)
- [Configuration](#configuration)
- [Module injection](#module-injection)
- [Boot lifecycle and recovery](#boot-lifecycle-and-recovery)
- [Build, releases, and changelog](#build-releases-and-changelog)
- [Compatibility](#compatibility)
- [Troubleshooting](#troubleshooting)
- [Security and limitations](#security-and-limitations)
- [Uninstall](#uninstall)
- [Repository layout](#repository-layout)
- [Development and verification](#development-and-verification)
- [License and attribution](#license-and-attribution)

---

## What it does

A normal KernelSU module stores its replacement files under
`/data/adb/modules/<id>/system/...` and relies on a mount to expose them. A
metamodule such as VoidZMount takes over that job itself.

At boot, VoidZMount:

1. loads a small kernel module that implements path redirection in the VFS;
2. scans the installed module directories;
3. converts their file trees into redirect, whiteout, opaque, and virtual
   directory rules;
4. sends those rules to the kernel through a keyring interface.

The result is path-level visibility without a mount. Tools that inspect mounts
do not see a new mount, and the redirection is applied per UID rule inside the
kernel.

VoidZMount is **not** a general-purpose root framework, a hiding tool, or a
replacement for KernelSU. It is a VFS redirection layer that runs as a
KernelSU metamodule.

---

## Features

- Mountless file and directory redirection at the Linux VFS layer.
- KernelSU metamodule lifecycle, including boot-time module injection.
- Global rules, per-UID rules, UID ranges, and ranges with a deny subset.
- Backed redirects for files and directories.
- Opaque directories that hide the original directory contents.
- Whiteouts that make a path appear not to exist.
- Synthetic empty virtual directories.
- Optional blocking of isolated application UIDs (`90000`–`99999`).
- Static, validated configuration read once when the driver loads.
- Installer driver selection with staged updates and previous-driver fallback.
- Bootloop guard that disables driver loading and injection after an incomplete
  boot, instead of retrying a possible hang forever.
- CI builds for eight Android GKI KMIs on arm64, with package validation.
- Public GitHub Releases with generated changelogs and Telegram notifications.

---

## How it works

### Kernel VFS engine

The kernel module is built from the sources in [`kernel/src`](kernel/src). It is
adapted from NoMount's GPL-2.0 VFS engine. When a rule targets a filesystem,
VoidZMount proxies the relevant superblock, inode, file, dentry, and xattr
operations so that a virtual path resolves to a backing path.

Virtual paths are indexed in a kernel hash table. The engine uses virtual
inodes, RCU-protected rule lookup, a UID bloom filter, and a sorted UID table to
keep the fast path short. The mount table itself is not modified.

The kernel module registers a keyring type named `voidzmount`. Userspace sends
one page of data per command, using the existing NoMount payload layout. The
private helper only uses two commands:

- `NM_CMD_GET_VERSION` for a silent probe;
- `NM_CMD_ADD_RULE` for batched global rules.

The public rule/UID/catalog/unload CLI from the earlier build has been removed.
The kernel ABI is kept compatible with the existing driver.

### Boot helper and injection

`bin/vzm-helper` is private to the installer and boot scripts. It supports only:

```text
vzm-helper --inject <absolute-module-path>
vzm-helper --probe
vzm-helper --try-lock
```

There is no PATH symlink, daemon, polling loop, or interactive command. The
helper walks each module tree, preserves the original NoMount partition and
marker semantics, and batches the resulting rules to the kernel.

### Rule flow

```text
rules.conf ───────────────► kernel module ──► VFS hooks
                                  ▲
module directories ──► vzm-helper ┘
```

`post-fs-data.sh` starts the driver and boot guard. `metamount.sh` performs
module injection after the regular post-fs-data phase. `boot-completed.sh`
clears the boot semaphore once Android reaches a completed boot.

---

## Requirements

- **Root manager:** KernelSU as the active metamodule. APatch has an adapter in
  `post-fs-data.sh`, but it is **not verified**.
- **Architecture:** arm64 (`armv8-a`) for the LKM. The installer also ships a
  32-bit helper and `lkmloader`, but no armv7 kernel module is produced.
- **Kernel:** Android GKI Linux 5.10, 5.15, 6.1, 6.6, 6.12, or 6.18.
- **Matching driver:** the LKM must match the running kernel's KMI and vermagic.
  Vendor kernels and unusual KMI builds may require an in-tree build.
- **Only one metamodule.** KernelSU allows one metamodule at a time. Remove
  another metamodule such as `meta-overlayfs` before installing VoidZMount.

Kernels older than 5.10 are rejected at compile time. Version-dependent kernel
APIs are isolated in the compatibility block of
[`kernel/src/voidzmount.h`](kernel/src/voidzmount.h) and
[`kernel/src/Makefile`](kernel/src/Makefile).

---

## Installation

1. Download the latest GitHub release ZIP.
2. Flash it in KernelSU Manager. The APatch path exists but is not verified.
3. Edit `/data/adb/voidzmount/config/rules.conf` if needed, then reboot.

The installer:

- detects whether the device is arm64 or arm;
- installs the matching `vzm-helper`;
- installs `lkmloader` when present;
- preserves an existing `rules.conf`;
- tries `ksud insmod`, then `apd insmod`, then `lkmloader`;
- stages the selected KMI driver and keeps a previous driver as fallback;
- removes only legacy `nm` symlinks whose target belongs to VoidZMount.

If the detected driver cannot be loaded and there is no usable fallback, the
installer aborts instead of leaving a module that cannot work.

### Upgrading from the old CLI build

The old public `nm` command is gone. Move any rules or UID settings you need
into `/data/adb/voidzmount/config/rules.conf`. The old `exclusions.list`,
`.block_isolated_uids`, and `service.sh` are no longer read.

---

## Configuration

The driver reads `/data/adb/voidzmount/config/rules.conf` once when it loads.
An alternate file can be passed as a module parameter:

```sh
insmod voidzmount.ko config=/path/to/rules.conf
```

### Syntax

One directive per line:

```text
uid <number>                          extra UID that bypasses redirection
block_isolated <0|1>                  block isolated app UIDs (90000-99999)
redirect <uid> <virtual> <real> [opaque]
whiteout <uid> <virtual>
virtual-dir <uid> <virtual>
```

`#` starts a comment only at the beginning of a line or after whitespace, so a
path may contain `#`.

### UID selectors

| Form | Meaning |
|------|---------|
| `global` | Apply to every UID. |
| `1000` | Apply to one UID. |
| `10000-19999` | Inclusive range. |
| `10000-19999!15000-15999` | Range with a denied subset. |

`uid` adds an extra UID that bypasses redirection. `block_isolated 1` extends
that behavior to isolated application UIDs.

### Examples

```text
uid 2000
block_isolated 0

# Redirect one file for every UID.
redirect global /system/bin/example /data/adb/modules/example/system/bin/example

# Redirect a file for app UIDs only.
redirect 10000-19999 /system/etc/example.conf /data/adb/voidzmount/files/example.conf

# Hide a path.
whiteout 10100 /system/app/Example

# Create an empty synthetic directory.
virtual-dir global /system/vendor/voidzmount-empty

# Hide the original directory contents while keeping the redirected directory.
redirect 10000-19999 /system/app/Example /data/adb/modules/example/system/app/Example opaque
```

### Validation

The whole file is validated before rules are applied. A malformed line, an
invalid UID range, an invalid path, or a missing backing path rejects the
configuration and the driver fails to load instead of applying partial state.
Paths must be absolute and must not contain whitespace. The file is limited to
64 KiB.

Apply changes by rebooting. There is no runtime reload, daemon, or polling loop.

---

## Module injection

`metamount.sh` scans `/data/adb/modules`. It skips:

- the `voidzmount` module itself;
- modules with a `disable` marker;
- modules with a `remove` marker;
- modules with a `skip_mount` marker.

For every remaining module, the helper walks these partitions when they exist
both in the module and on the device:

```text
system system_ext vendor odm product apex oem
optics prism mi_ext
my_bigball my_carrier my_company my_engineering my_heytap
my_manifest my_preload my_product my_region my_reserve my_stock
```

A module directory such as `system/vendor/lib/...` is mapped to `/vendor/lib/...`
for a known partition, matching NoMount's partition behavior.

### File and directory semantics

| Module entry | Result |
|--------------|--------|
| Regular file | Redirect rule for the virtual path. |
| Character device | Whiteout. |
| Symlink | Followed; a broken symlink is skipped. |
| `.replace` in a directory | Opaque directory if it has content, otherwise whiteout. |
| `.remove` in a directory | Whiteout. |
| Empty directory | No rule by itself; child entries are still processed. |

Symlink cycles are detected with device/inode ancestry checks and rejected.
`trusted.overlay.opaque=y` is also recognized as an opaque marker.

Injection adds global rules. It does not mount the module tree, and it does not
modify the module directory.

---

## Boot lifecycle and recovery

### Boot sequence

```text
post-fs-data.sh
  ├─ ensure default rules.conf
  ├─ bootloop_check
  ├─ load the selected LKM
  ├─ APatch only: run metamount.sh once
  └─ set the module description

metamount.sh (KernelSU metamodule hook)
  ├─ bootloop_check
  ├─ ensure LKM is loaded
  ├─ acquire injection lock
  └─ inject every eligible module

boot-completed.sh
  └─ remove the boot semaphore
```

### Bootloop guard

At the start of boot, `common.sh` writes the current kernel boot ID to
`/data/adb/voidzmount/.booting`. `boot-completed.sh` removes that file after a
completed boot.

If the next boot finds a semaphore from a **different** boot ID, it assumes the
previous boot did not complete. It then:

- creates `/data/adb/voidzmount/disable`;
- updates the module description with `[Bootloop prevented]`;
- skips driver loading and injection.

This prevents a driver or rule problem from causing an endless reboot loop. It
does **not** automatically reboot the device.

### Recovery

If the guard triggers:

1. Read the kernel log:

   ```sh
   dmesg | grep -i voidzmount
   ```

2. Fix `rules.conf` or remove the module that caused the problem.
3. Remove the disable marker:

   ```sh
   rm -f /data/adb/voidzmount/disable
   ```

4. Reboot.

You can also disable or remove the module from KernelSU Manager. Keep a working
recovery method before testing a new driver or ruleset.

### Driver selection and rollback

The installer selects a driver in this order:

1. exact KMI driver (`voidzmount-<android>-<kernel>.ko`);
2. another driver matching the kernel version;
3. previous installed driver, when available.

A loaded-but-incompatible driver is rejected by the probe or by `insmod`, and
the installer either stages the previous driver for the next boot or aborts.
The boot scripts similarly try the staged driver, the exact KMI, fallback KMIs,
and the previous driver.

---

## Build, releases, and changelog

### CI builds

- [`.github/workflows/build-lkm.yml`](.github/workflows/build-lkm.yml) builds
  `voidzmount.ko` for eight Android GKI KMIs on arm64:
  `android12-5.10`, `android13-5.10`, `android13-5.15`, `android14-5.15`,
  `android14-6.1`, `android15-6.6`, `android16-6.12`, and `android17-6.18`.
- [`.github/workflows/build.yml`](.github/workflows/build.yml) builds
  `vzm-helper` for arm64 and arm, builds `lkmloader`, packages the module,
  validates the flashable layout, and publishes the result.

The package validation checks the required scripts and config, the module ID,
`metamodule=true`, the arm64 helper, and that every included LKM is an arm64
module with `module.prop` at the ZIP root.

### Releases

A push to `master` publishes a GitHub Release:

| Commit type | Tag | Release |
|-------------|-----|---------|
| `voidzmount: bump the version from vX.Y.Z to vA.B.C` | `vA.B.C` | Normal release |
| Any other master commit | `build-<commit-count>-<short-sha>` | Normal release, marked latest |

Every master release is marked as **Latest**, so the newest master build is the
one shown on the repository's release page. Development and manual builds stay
as workflow artifacts instead; those downloads require a GitHub login and
expire according to artifact retention.

### Automatic changelog

The build generates `CHANGELOG.md` and `CHANGELOG.json` from commits since the
previous successful build on the same branch. If that lookup is unavailable, it
falls back to the latest reachable tag. The changelog is packaged in the ZIP and
used as the release body, together with the exact source links.

Telegram receives the release link, commit, and changelog after a successful
build. Notification failure is reported as a warning and does not fail the
build.

### Source and licenses in the package

The ZIP contains:

```text
NOTICE
SOURCE.txt
CHANGELOG.md
CHANGELOG.json
licenses/GPL-2.0.txt
licenses/GPL-3.0.txt
licenses/NoMount-userspace.md
```

`SOURCE.txt` records the exact VoidZMount commit and the external `lkmloader`
commit used for the build. Complete source stays on GitHub; no source archive is
shipped inside the module ZIP.

### Local and in-tree builds

CI is the supported build path. For an in-tree kernel build:

```sh
sh /path/to/VoidZMount/kernel/setup.sh --local /path/to/VoidZMount/kernel/src
```

Then enable `CONFIG_VOIDZMOUNT` in the kernel configuration and build the kernel.
An in-tree build initializes before `/data` is mounted, so it starts with an
empty ruleset unless an early-mounted `config=` file is supplied. Use the
loadable module for normal rule-based redirection.

To remove the in-tree integration:

```sh
sh /path/to/VoidZMount/kernel/setup.sh --cleanup
```

---

## Compatibility

### Build matrix

| Target | CI build + modpost |
|--------|--------------------|
| GKI `android12-5.10` arm64 | **PASS** |
| GKI `android13-5.10` arm64 | **PASS** |
| GKI `android13-5.15` arm64 | **PASS** |
| GKI `android14-5.15` arm64 | **PASS** |
| GKI `android14-6.1` arm64 | **PASS** |
| GKI `android15-6.6` arm64 | **PASS** |
| GKI `android16-6.12` arm64 | **PASS** |
| GKI `android17-6.18` arm64 | **PASS** |
| armv7-a kernel module | **NOT PRODUCED** |

Successful modpost means the DDK kernel tree resolved the required exported
symbols. It does not prove runtime behavior, vermagic on a specific device
build, or vendor-kernel compatibility.

### Runtime status

| Area | Status |
|------|--------|
| Basic install, boot, and module mounting on one physical arm64 Android device | **Confirmed** |
| Full VFS operation coverage on that device | **Not exhaustively verified** |
| Every KMI on real devices | **Not verified** |
| Vendor/custom kernels | **Not verified; in-tree build may be required** |
| APatch adapter | **Not verified** |
| armv7 kernel driver | **Not produced** |

Do not treat a successful CI build as universal device compatibility. A driver
built for one KMI can be rejected by a kernel with different vermagic, missing
symbols, or vendor backports.

---

## Troubleshooting

### Module installed but paths are not redirected

1. Confirm the module is enabled in KernelSU Manager.
2. Check that `/data/adb/voidzmount/disable` does not exist.
3. Check whether the driver is loaded:

   ```sh
   grep voidzmount /proc/modules
   ```

4. Check the kernel log:

   ```sh
   dmesg | grep -i voidzmount
   ```

5. Confirm the rules file is valid and the backing paths exist.
6. Reboot after editing rules; there is no runtime reload.

### `Kernel VFS driver missing` or installer abort

The driver for the running KMI is missing, rejected, or incompatible. Use a
release built for the matching KMI, or build the module in-tree for a vendor
kernel. A 32-bit armv7 kernel has no matching LKM.

### Bootloop guard triggered

Read the log, fix the rule or module that caused the failure, remove
`/data/adb/voidzmount/disable`, and reboot. If you cannot boot, disable or remove
the module from KernelSU Manager or use your recovery environment.

### Rules are rejected and the driver does not load

The configuration is validated as a whole. Check for malformed directives,
unsupported UID ranges, relative paths, whitespace in paths, or missing backing
paths. The kernel log reports the configuration failure.

### `File exists` during installation

The driver is already loaded. This is normal during an upgrade; the probe and
installer handle the staged-driver path. If the newly staged driver is not
usable, the installer keeps the previous driver for the next boot.

### Telegram or artifact download problems

Master releases are public. Development and manual workflow artifacts require a
GitHub login and expire with artifact retention. Notification failures are
warnings and do not change the build result.

### APatch

The APatch adapter is present in `post-fs-data.sh`, but it is not verified. Do
not assume feature parity with KernelSU.

---

## Security and limitations

- **Boot risk.** The driver loads during `post-fs-data` and hooks VFS
  operations. A crash or deadlock in a hook can prevent boot. Keep recovery
  access and a backup before testing.
- **Kernel-level trust.** A bug in the driver can affect every process that
  touches a redirected path. This is not a sandbox.
- **Static configuration.** Rules are read once at driver load and module
  injection runs once after `post-fs-data`. There is no live reload or daemon.
- **Partial proxying.** Only implemented VFS operations are proxied. Unusual
  operations may fall back to native behavior or return an error.
- **Cross-superblock backing.** Proxied reads, writes, and mmap use the backing
  inode's page cache while the visible mount is used for freeze accounting. On
  Linux 5.10, avoid freezing the backing filesystem while rules are active.
- **No hiding.** VoidZMount does not attempt to conceal its hooks or module.
- **No universal compatibility.** KMI, vermagic, vendor backports, and device
  policy can all affect loading.
- **In-tree ordering.** An in-tree build initializes before `/data` is mounted
  and cannot read the default rules path; use the LKM for normal use.
- **Hot install.** The optional KernelSU hot-install path moves module
  directories during installation. Reboot after installing to apply the new VFS
  rules and avoid relying on a partially applied install.

---

## Uninstall

Remove the module from KernelSU Manager or APatch Manager. `uninstall.sh` then:

- deletes `/data/adb/voidzmount`;
- removes legacy `nm` symlinks only when their target belongs to VoidZMount.

The module does not persist anything outside its own data directory. Reboot
after uninstalling so the driver and injected rules are gone.

---

## Repository layout

| Path | Purpose |
|------|---------|
| `kernel/src/` | VFS engine, rule API, KMI compatibility, kernel Makefile. |
| `kernel/setup.sh` | In-tree kernel integration and cleanup. |
| `userspace/src/` | Private boot helper (`vzm-helper`). |
| `module/` | KernelSU module scripts, default rules, module metadata, notices. |
| `module/customize.sh` | Installer, architecture selection, driver staging. |
| `module/common.sh` | Shared boot helpers, driver loading, bootloop guard. |
| `module/post-fs-data.sh` | Early boot setup and APatch adapter. |
| `module/metamount.sh` | Module scan and rule injection. |
| `module/boot-completed.sh` | Clears the boot semaphore. |
| `module/metainstall.sh` | KernelSU hot-install handling. |
| `module/uninstall.sh` | Data and owned-symlink cleanup. |
| `.github/workflows/build-lkm.yml` | Multi-KMI kernel module build. |
| `.github/workflows/build.yml` | Helper/lkmloader build, package, release, notify. |
| `.github/scripts/build_notes.py` | Automatic changelog generation. |
| `.github/scripts/notify.py` | Telegram status and download notification. |
| `README.md` | This document. |
| `userspace/README.md` | Helper derivation and scope. |

---

## Development and verification

The supported validation path is:

1. build all eight GKI KMIs in CI;
2. build the arm64 and arm helpers and `lkmloader`;
3. validate the flashable ZIP layout and binary architectures;
4. generate the changelog and publish the release;
5. test the resulting ZIP on a real device with recovery available.

The helper has an offline differential test against the reference NoMount
traversal. In the last audit, 133 generated rules were identical across marker,
symlink, partition, batching, and error cases. This covers userspace rule
generation, not kernel runtime behavior.

The last recorded CI verification for this README was commit `d9eb8da`
(2026-12-12): all eight KMI builds, packaging, release, and notification
succeeded, and the basic device test had already confirmed module mounting.

---

## License and attribution

Project-level files are licensed under the
[GNU General Public License v3.0](LICENSE). The kernel sources in `kernel/src`
retain the **GPL-2.0** license and their NoMount attribution.

VoidZMount is maintained by ditzz/karr.

### NoMount

The kernel VFS engine (`kernel/src/voidzmount.c` and
`kernel/src/voidzmount.h`) is adapted from NoMount's GPL-2.0
`nomount.c`/`nomount.h`:

- Original: <https://github.com/maxsteeel/nomount>
- Copyright (C) maxsteeel.
- The VFS core and the keyring payload protocol are reused so the boot helper
  can translate module trees into rules.
- VoidZMount adds its static configuration file, module lifecycle, installer,
  boot guard, and release tooling.

The userspace helper (`userspace/src`) is also derived from NoMount's
`nm.c`/`nm.h` and remains GPL-3.0. It is **not** a clean-room implementation.
The public CLI, rule/UID controls, listing, and unload commands were removed;
the partition walk, marker/symlink semantics, and batched keyring transport were
kept.

`lkmloader` is external GPL-3.0 software from
<https://github.com/maxsteeel/lkmloader>. The exact commit used for a build is
recorded in `SOURCE.txt`.

### Source and notices

CI packages both GPL license texts, the NoMount userspace notice, `NOTICE`, and
`SOURCE.txt` with the binary module. Complete source stays on GitHub at the
commit recorded in `SOURCE.txt`; the module ZIP does not contain a source
archive.

Removing public commands does not remove GPL obligations, copyright notices, or
NoMount attribution. Third-party code remains subject to its own notices and
license terms.
