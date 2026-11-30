obj-$(CONFIG_VOIDZMOUNT) += voidzmount.o

VOIDZMOUNT_COMMIT_COUNT ?= 0

ccflags-y += -O2 \
             -DVOIDZMOUNT_COMMIT_COUNT=$(VOIDZMOUNT_COMMIT_COUNT) \
             -fno-unwind-tables \
             -fno-asynchronous-unwind-tables \
             -fno-ident \
             -Wno-unused-variable \
             $(call cc-option,-Wno-unused-but-set-variable)
