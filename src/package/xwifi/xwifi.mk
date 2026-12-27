################################################################################
#
# xwifi (X11 window for Wi-Fi networks, front end of wifid)
#
################################################################################

XWIFI_VERSION = 1
XWIFI_SITE = $(BR2_EXTERNAL_COREP4X_PATH)/package/xwifi
XWIFI_SITE_METHOD = local
XWIFI_LICENSE = GPL-2.0
XWIFI_DEPENDENCIES = host-pkgconf xlib_libX11 xlib_libXft fontconfig freetype

define XWIFI_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -I$(STAGING_DIR)/usr/include/freetype2 \
		-o $(@D)/xwifi $(@D)/xwifi.c $(TARGET_LDFLAGS) \
		`$(PKG_CONFIG_HOST_BINARY) --libs x11 xft fontconfig freetype2` -lm
endef

define XWIFI_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/xwifi $(TARGET_DIR)/usr/bin/xwifi
endef

$(eval $(generic-package))
