# M5Stack CoreP4X external build hooks.
# Inherits ESP32-P4 toolchain, p4-firmware, and static-pie flags from
# esp32-s31-linux-main/buildroot-external via multi-BR2_EXTERNAL chaining.

COREP4X_BOARD_DIR := $(BR2_EXTERNAL_COREP4X_PATH)/board/m5stack-corep4x

include $(sort $(wildcard $(BR2_EXTERNAL_COREP4X_PATH)/package/*/*.mk))

ifeq ($(BR2_LINUX_KERNEL),y)
ifneq ($(filter espressif/esp32p4-m5stack-corep4x-mmu,$(call qstrip,$(BR2_LINUX_KERNEL_INTREE_DTS_NAME))),)
LINUX_MAKE_FLAGS += CFLAGS_esp32p4-dsi.o=-I$(LINUX_DIR)/drivers/video/fbdev

define COREP4X_WIRE_KERNEL_DRIVERS
	python3 "$(COREP4X_BOARD_DIR)/wire-kernel-drivers.py" "$(@D)" "$(COREP4X_BOARD_DIR)/dts/esp32p4-m5stack-corep4x-mmu.dts"
endef
LINUX_POST_PATCH_HOOKS += COREP4X_WIRE_KERNEL_DRIVERS
# The wiring is idempotent: also run it before every kernel build so DTS and
# patcher edits in src/ reach an already-patched tree (linux-rebuild).
LINUX_PRE_BUILD_HOOKS += COREP4X_WIRE_KERNEL_DRIVERS
endif
endif
