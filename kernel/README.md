# VoidZMount - Kernel Integration

VoidZMount can be compiled directly into your kernel (`CONFIG_VOIDZMOUNT=y`) or built as a Loadable Kernel Module (`voidzmount.ko`).

## Automatic Local Integration

From the root of your kernel source tree:

```bash
sh /path/to/VoidZMount/kernel/setup.sh --local /path/to/VoidZMount/kernel/src