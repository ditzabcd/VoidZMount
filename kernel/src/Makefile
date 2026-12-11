obj-$(CONFIG_VOIDZMOUNT) += voidzmount.o

VOIDZMOUNT_COMMIT_COUNT ?= 0

# Android common kernel 5.10 passes flags to xattr_handler->get; upstream 5.10
# does not. Both report the same version, so probe the actual header.
VZM_XATTR_GET_FLAGS := $(shell awk '/int \(\*get\)/{f=1} f{printf "%s ",$$0} f&&/;/{exit}' $(srctree)/include/linux/xattr.h 2>/dev/null | grep -q 'int flags' && echo y)
ccflags-$(VZM_XATTR_GET_FLAGS) += -DVZM_XATTR_GET_HAS_FLAGS

# Deprecated (pre-5.8) xattr_handler->__get, kept for vendor backports.
VZM_XATTR_HAS__GET := $(shell grep -qE '\(\*[[:space:]]*__get\)' $(srctree)/include/linux/xattr.h 2>/dev/null && echo y)
ccflags-$(VZM_XATTR_HAS__GET) += -DNM_HAS_XATTR__GET

ccflags-y += -std=gnu11 \
             -O2 \
             -DVOIDZMOUNT_COMMIT_COUNT=\"$(VOIDZMOUNT_COMMIT_COUNT)\" \
             -fno-unwind-tables \
             -fno-asynchronous-unwind-tables \
             -fno-ident \
             -Wno-declaration-after-statement \
             -Wno-unused-variable \
             $(call cc-option,-Wno-unused-but-set-variable)
