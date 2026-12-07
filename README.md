# VoidZMount

**lightweight kernel-level VFS path redirection metamodule for KernelSU and APatch.**

VoidZMount redirects filesystem paths and injects virtual files directly inside the Linux kernel Virtual File System (VFS) layer. It does not create OverlayFS layers, bind mounts, or mount namespaces.

---

## Architecture

VoidZMount operates entirely within the kernel VFS layer rather than utilizing traditional mount namespaces or overlay file systems.

### How It Works

1. **Key-Type Payload Interface:** The module registers a custom Linux key type (`voidzmount`). Userspace passes a single page-aligned 4KB payload through `add_key` to deliver rules, UIDs, and control commands to the kernel.
2. **VFS Hooking:** Rather than mounting file systems, VoidZMount intercepts and hijacks superblock operations (`super_operations`), inode operations (`inode_operations`), file operations (`file_operations`), dentry operations (`dentry_operations`), and extended attribute handlers (`s_xattr`) on the filesystem that backs each rule.
3. **Virtual Inodes & Leaves:** Virtual paths are indexed in a 1024-bucket kernel hash table (`vzm_leaves_ht`) and represented via virtual inodes created with `iget5_locked` and custom `i_private` metadata (`struct vzm_inode_info`). Lookups, readdir, open, read, write, mmap, and xattr operations transparently proxy to backing real files or directories.
4. **RCU & UID Bitmap Fast Path:** Path and UID matching leverage lock-free RCU lookups; a 1024-bit UID bitmap rejects non-matching UIDs before the sorted UID array is scanned.

### Why It Is Not OverlayFS or Magic Mount

- **No Mount Entries:** VoidZMount does not create mount points in `/proc/mounts`, mount namespaces, or loop devices.
- **Direct VFS Proxying:** Instead of overlaying whole directory trees, it targets specific virtual-to-real file mappings at the inode and dentry level.
- **Low Memory Footprint:** Allocates virtual inodes and per-rule arrays only for configured paths; there is no parallel mount or copied directory tree.

---

## Features

- **Mountless VFS Redirection:** Intercepts path lookups and operations directly in-kernel.
- **Per-UID Isolation & Bypass:** Route, redirect, or bypass paths globally, per-UID, or across UID ranges with deny-list exceptions.
- **Isolated Process Blocking:** Optional security guard to block untrusted isolated app UIDs (`90000–99999`).
- **Built-in Bootloop Guard:** Uses `boot_id` semaphore protection to automatically disable redirection if a boot fails before reaching `boot-completed`.
- **Hot-Install Support:** When KernelSU hot-install is available, `metainstall.sh` applies VFS rules immediately instead of waiting for the next boot.

---

## Requirements

- **Root Manager:** KernelSU (with Metamodule support) or APatch.
- **Kernel:** Android GKI kernels `android12-5.10` through `android17-6.18` (`arm64` or `x86_64`), or a custom Linux kernel compiled with `CONFIG_VOIDZMOUNT=y`.

---

## Build & CI System

VoidZMount is built automatically via GitHub Actions:

- **LKM Matrix Builds (`build-lkm.yml`):** Compiles `voidzmount.ko` against multiple Android GKI KMI versions (5.10, 5.15, 6.1, 6.6, 6.12, 6.18) for both `arm64` and `x86_64`.
- **Userspace & CLI (`build.yml`):** Compiles the freestanding, static Zig-optimized `vzm` CLI binary and `lkmloader`.
- **Packaging & Releases (`release.yml`):** Automatically packages modules and publishes release archives upon version bump commits.

---

## Installation

1. Download the latest `VoidZMount-vX.Y.Z-release-<count>.zip` from the [Releases](../../releases) page, or use the release artifact produced by the build workflow.
2. Flash the ZIP in **KernelSU Manager** or **APatch Manager**.
3. Reboot the device, unless your KernelSU install path supports hot-install.

---

## CLI Usage (`vzm`)

```sh
# Check kernel driver status and protocol version
vzm version

# Load all active modules under /data/adb/modules
vzm module load /data/adb/modules/<mod_id>

# Manage redirection rules manually
vzm rule add <virtual_path> <real_path>
vzm rule del <virtual_path>
vzm rule list
vzm rule clear

# Manage UID bypass rules and isolated process blocking
vzm uid add <uid>
vzm uid del <uid>
vzm uid list
vzm uid block_isolated on|off
```

---

## Limitations & Known Issues

- The LKM must match the running kernel's KMI and vermagic. CI produces modules for the listed GKI KMIs; custom or vendor kernels may require an in-tree build with `CONFIG_VOIDZMOUNT=y`.
- VoidZMount hooks live kernel VFS operations. It does not attempt to hide those hooks, and code that inspects kernel memory or symbols can observe them.
- Only the operations implemented by the driver are proxied. Unusual filesystem operations can fall back to native behavior or return an error.
- Unloading the LKM while filesystems are mounted and rules are active is not a safe hot-unplug operation; the driver restores hooks on exit but cannot freeze in-flight VFS callbacks.
- No Android runtime test suite is included in this repository. Verification is limited to static review and CI compilation.

---

## License

Licensed under the [GNU General Public License v3.0](LICENSE).

---

## Acknowledgments

Special thanks to the developers and contributors of [NoMount](https://github.com/maxsteeel/nomount).

NoMount was consulted during the research and exploration of mountless Android module management and VFS-based approaches. We acknowledge the prior work and technical contributions of its original authors.

VoidZMount maintains its own project identity and development direction.

**Original project:** https://github.com/maxsteeel/nomount

All third-party code remains subject to its respective copyright notices and license terms.
