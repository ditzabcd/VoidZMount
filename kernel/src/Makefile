# Makefile for VoidZMount

ifneq ($(VOIDZMOUNT_COMMIT_COUNT),)
ccflags-y += -DVOIDZMOUNT_COMMIT_COUNT=\"$(VOIDZMOUNT_COMMIT_COUNT)\"
endif

obj-$(CONFIG_VOIDZMOUNT) += voidzmount.o
ccflags-y += -std=gnu11 -Wno-declaration-after-statement -O3 -fno-stack-protector

ifeq ($(shell grep -qE '\(\*[[:space:]]*__get\)' $(srctree)/include/linux/xattr.h 2>/dev/null && echo 1 || echo 0),1)
ccflags-y += -DVZM_HAS_XATTR__GET
endif