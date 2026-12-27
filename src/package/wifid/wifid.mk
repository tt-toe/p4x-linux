################################################################################
#
# wifid (Wi-Fi control for the Stamp-AddOn C6)
#
################################################################################

WIFID_VERSION = 1
WIFID_SITE = $(BR2_EXTERNAL_COREP4X_PATH)/package/wifid
WIFID_SITE_METHOD = local
WIFID_LICENSE = GPL-2.0

define WIFID_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall $(TARGET_LDFLAGS) -o $(@D)/wifid $(@D)/wifid.c
endef

define WIFID_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/wifid $(TARGET_DIR)/usr/sbin/wifid
	ln -sf ../sbin/wifid $(TARGET_DIR)/usr/bin/wifictl
endef

$(eval $(generic-package))
