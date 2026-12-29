# SPDX-License-Identifier: GPL-2.0-only
# Root orchestration Makefile for M5Stack CoreP4X + Faces 3 Linux
.DEFAULT_GOAL := help

ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
PYTHON ?= python3

.PHONY: sync check-sync test bootstrap config source linux image sd-image clean help

sync:
	$(PYTHON) "$(ROOT)/src/scripts/sync-to-external.py"

check-sync:
	$(PYTHON) "$(ROOT)/src/scripts/sync-to-external.py" --check

test:
	$(PYTHON) "$(ROOT)/tests/test-faces3-kbd.py"
	$(PYTHON) "$(ROOT)/tests/test-skk.py"
	$(PYTHON) "$(ROOT)/tests/test-wifid.py"
	$(PYTHON) "$(ROOT)/tests/test-esp-hosted-rx.py"
	$(PYTHON) "$(ROOT)/tests/test-corep4x-config.py"

bootstrap:
	$(MAKE) -C "$(ROOT)/src" bootstrap

config: sync
	$(MAKE) -C "$(ROOT)/src" config

source: sync
	$(MAKE) -C "$(ROOT)/src" source

linux: sync
	$(MAKE) -C "$(ROOT)/src" linux

image: sync
	$(MAKE) -C "$(ROOT)/src" image

sd-image: sync
	$(MAKE) -C "$(ROOT)/src" sd-image

clean:
	$(MAKE) -C "$(ROOT)/src" clean

help:
	@printf '%s\n' \
		'M5Stack CoreP4X + Faces 3 Linux targets:' \
		'  make sync        Sync raw sources in src/ into patch-based br2-external-corep4x/' \
		'  make check-sync  Verify src/ and br2-external-corep4x/ are in sync' \
		'  make test        Run host unit tests (Faces Keyboard3, Japanese input, Wi-Fi)' \
		'  make bootstrap   Fetch Buildroot, upstream base, and Linux kernel tarball' \
		'  make config      Configure Buildroot with corep4x_defconfig' \
		'  make source      Pre-download all Buildroot sources into BR2_DL_DIR' \
		'  make linux       Build Linux 6.18 MMU xipImage + CoreP4X DTB' \
		'  make image       Build standalone p4-corep4x_full_flash.bin' \
		'  make sd-image    Build p4-corep4x_microsd.img (TinyX/Xfbdev + dwm + st)'
