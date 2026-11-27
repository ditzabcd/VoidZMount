# VoidZMount

**Ultra-lightweight kernel-level VFS path redirection metamodule for KernelSU and APatch.**

VoidZMount redirects filesystem paths and injects virtual files directly inside the Linux kernel Virtual File System (VFS) layer—eliminating OverlayFS mounts, bind-mount clutter, and mount namespace overhead.

---

## Key Features

- **Zero-Mount VFS Redirection:** Hooks `inode_operations`, `file_operations`, and `dentry_operations` in-kernel without creating mount entries in `/proc/mounts`.
- **Featherweight Footprint:** Pure C kernel driver (`voidzmount.ko`) paired with a freestanding, static Zig-compiled CLI (`vzm`)—no WebUI or bloated runtime dependencies.
- **Per-UID Isolation & Rules:** Route or hide paths globally, per-UID, or across UID ranges with deny-list exceptions and isolated process blocking (`90000–99999`).
- **RCU & Bloom-Filter Fast Path:** Lock-free RCU lookups with 1024-bit Bloom filters for near-zero VFS latency overhead.
- **Built-in Bootloop Guard:** Automatic `boot_id` semaphore protection disables the module if a boot fails before `boot-completed`.
- **Broad Kernel Compatibility:** Supports Android GKI 5.10 through 6.18+ (`arm64` & `x86_64`) via prebuilt LKMs or direct in-tree kernel integration.

---

## Requirements

- **Root Manager:** KernelSU (with Metamodule support) or APatch
- **Kernel:** GKI `android12-5.10` to `android17-6.18` (precompiled LKMs included), or a custom kernel compiled with `CONFIG_VOIDZMOUNT=y`

---

## Installation

1. Download the latest `VoidZMount-vX.Y.Z-release.zip` from the [Releases](../../releases) page.
2. Flash the ZIP in **KernelSU Manager** or **APatch Manager**.
3. Reboot your device.

> **Hot-Install Support:** On KernelSU, installing or updating modules triggers VoidZMount's `metainstall.sh` to inject VFS rules immediately without requiring an extra reboot.

---

## CLI Usage (`vzm`)

VoidZMount installs the `vzm` binary and symlinks it into `/data/adb/ksu/bin/vzm` (or `/data/adb/ap/bin/vzm`).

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

# Manage UID exclusions (bypass VFS redirection for specific apps)
vzm uid add <uid>
vzm uid del <uid>
vzm uid list
vzm uid block_isolated on|off