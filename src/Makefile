# SPDX-License-Identifier: GPL-2.0-only
# Standalone build Makefile for M5Stack CoreP4X + Faces 3 Linux
.DEFAULT_GOAL := image

SRC_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
ROOT := $(abspath $(SRC_DIR)/..)
UPSTREAM_EXT := $(ROOT)/esp32-s31-linux-main/buildroot-external
COREP4X_EXT := $(ROOT)/br2-external-corep4x
BUILDROOT_DIR ?= $(SRC_DIR)/buildroot
OUT_DIR ?= $(SRC_DIR)/out-corep4x
SD_OUT_DIR ?= $(SRC_DIR)/out-corep4x-x11-sd
BR2_DL_DIR ?= $(SRC_DIR)/cache/downloads/buildroot
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
PYTHON ?= python3

# Sanitize PATH for WSL/Windows interop (Buildroot rejects spaces in PATH)
CLEAN_PATH := /usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin

BUILDROOT_MAKE = PATH="$(CLEAN_PATH)" $(MAKE) -C "$(BUILDROOT_DIR)" O="$(OUT_DIR)" \
	BR2_EXTERNAL="$(UPSTREAM_EXT):$(COREP4X_EXT)" \
	BR2_DL_DIR="$(BR2_DL_DIR)" \
	BR2_JLEVEL="$(JOBS)"

SD_BUILDROOT_MAKE = PATH="$(CLEAN_PATH)" $(MAKE) -C "$(BUILDROOT_DIR)" O="$(SD_OUT_DIR)" \
	BR2_EXTERNAL="$(UPSTREAM_EXT):$(COREP4X_EXT)" \
	BR2_DL_DIR="$(BR2_DL_DIR)" \
	BR2_JLEVEL="$(JOBS)"

.PHONY: bootstrap sync check-sync fetch-linux source sd-source config linux rootfs image sd-config sd-image clean help

bootstrap:
	sh "$(SRC_DIR)/scripts/bootstrap.sh" "$(BUILDROOT_DIR)" "$(ROOT)/esp32-s31-linux-main" "$(BR2_DL_DIR)"

sync:
	$(PYTHON) "$(SRC_DIR)/scripts/sync-to-external.py"

check-sync:
	$(PYTHON) "$(SRC_DIR)/scripts/sync-to-external.py" --check

fetch-linux:
	sh "$(SRC_DIR)/scripts/fetch-linux.sh" "$(BR2_DL_DIR)"

$(BUILDROOT_DIR)/Makefile:
	@printf 'Buildroot not found at %s. Run "make -C src bootstrap" first.\n' "$(BUILDROOT_DIR)" >&2
	@exit 1

$(OUT_DIR)/.config: $(BUILDROOT_DIR)/Makefile $(SRC_DIR)/configs/corep4x_defconfig
	$(PYTHON) "$(SRC_DIR)/scripts/sync-to-external.py"
	$(BUILDROOT_MAKE) corep4x_defconfig

config: $(BUILDROOT_DIR)/Makefile sync
	$(BUILDROOT_MAKE) corep4x_defconfig

source: $(OUT_DIR)/.config fetch-linux
	$(BUILDROOT_MAKE) source

linux: $(OUT_DIR)/.config fetch-linux
	$(BUILDROOT_MAKE) linux

rootfs image: $(OUT_DIR)/.config fetch-linux
	$(BUILDROOT_MAKE) source
	$(BUILDROOT_MAKE)
	@printf '\nOutput flash image: %s/images/p4-corep4x_full_flash.bin\n' "$(OUT_DIR)"

$(SD_OUT_DIR)/.config: $(BUILDROOT_DIR)/Makefile $(SRC_DIR)/configs/corep4x_x11_sd_defconfig
	$(PYTHON) "$(SRC_DIR)/scripts/sync-to-external.py"
	$(SD_BUILDROOT_MAKE) corep4x_x11_sd_defconfig

sd-config: $(BUILDROOT_DIR)/Makefile sync
	$(SD_BUILDROOT_MAKE) corep4x_x11_sd_defconfig

sd-source: $(SD_OUT_DIR)/.config
	$(SD_BUILDROOT_MAKE) source

sd-image: $(SD_OUT_DIR)/.config
	$(SD_BUILDROOT_MAKE) source
	$(SD_BUILDROOT_MAKE)
	@printf '\nOutput MicroSD image: %s/images/p4-corep4x_microsd.img\n' "$(SD_OUT_DIR)"

clean:
	rm -rf "$(OUT_DIR)" "$(SD_OUT_DIR)"

help:
	@printf '%s\n' \
		'Standalone src/ build commands:' \
		'  make -C src bootstrap   Clone Buildroot, upstream base, and pre-fetch Linux kernel' \
		'  make -C src sync        Sync src/ raw sources to br2-external-corep4x/' \
		'  make -C src source      Pre-download all Buildroot package sources into BR2_DL_DIR' \
		'  make -C src image       Build p4-corep4x_full_flash.bin (compact image for the 16 MiB flash)' \
		'  make -C src sd-image    Build p4-corep4x_microsd.img (TinyX/Xfbdev + dwm + st)' \
		'  make -C src linux       Build kernel only'
