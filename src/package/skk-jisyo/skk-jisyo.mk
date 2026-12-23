################################################################################
#
# skk-jisyo (SKK-JISYO.L, converted for skk.c in st)
#
################################################################################

SKK_JISYO_VERSION = 14a1df7ec8f84410f5fb006978cf00878768150a
SKK_JISYO_SOURCE = SKK-JISYO.L
SKK_JISYO_SITE = https://raw.githubusercontent.com/skk-dev/dict/$(SKK_JISYO_VERSION)
SKK_JISYO_LICENSE = GPL-2.0+
SKK_JISYO_DEPENDENCIES = host-python3

define SKK_JISYO_EXTRACT_CMDS
	cp $(SKK_JISYO_DL_DIR)/$(SKK_JISYO_SOURCE) $(@D)/
endef

define SKK_JISYO_BUILD_CMDS
	iconv -f EUC-JISX0213 -t UTF-8 $(@D)/SKK-JISYO.L > $(@D)/SKK-JISYO.L.utf8
	$(HOST_DIR)/bin/python3 $(BR2_EXTERNAL_COREP4X_PATH)/package/st/mkskkdict.py \
		$(@D)/SKK-JISYO.L.utf8 $(@D)/SKK-JISYO.L.idx
endef

define SKK_JISYO_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/SKK-JISYO.L.idx $(TARGET_DIR)/usr/share/skk/SKK-JISYO.L.idx
endef

$(eval $(generic-package))
