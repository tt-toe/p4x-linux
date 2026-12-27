################################################################################
#
# corep4x-config (config-tui, config-x11, corep4x-sleepd, corep4x-cfg-helper)
#
################################################################################

COREP4X_CONFIG_VERSION = 1
COREP4X_CONFIG_SITE = $(BR2_EXTERNAL_COREP4X_PATH)/package/corep4x-config
COREP4X_CONFIG_SITE_METHOD = local
COREP4X_CONFIG_LICENSE = GPL-2.0

ifeq ($(BR2_PACKAGE_COREP4X_CONFIG_X11),y)
COREP4X_CONFIG_DEPENDENCIES += host-pkgconf xlib_libX11 xlib_libXft fontconfig freetype

define COREP4X_CONFIG_BUILD_X11
	$(TARGET_CC) $(TARGET_CFLAGS) -ffunction-sections -fdata-sections -Wall -Wextra \
		-I$(STAGING_DIR)/usr/include/freetype2 \
		-o $(@D)/config-x11 $(@D)/config_x11.c $(@D)/wifi_client.c $(@D)/sys_config.c \
		$(TARGET_LDFLAGS) -Wl,--gc-sections \
		`$(PKG_CONFIG_HOST_BINARY) --libs x11 xft fontconfig freetype2` -lm
endef

define COREP4X_CONFIG_INSTALL_X11
	$(INSTALL) -D -m 0755 $(@D)/config-x11 $(TARGET_DIR)/usr/bin/config-x11
	ln -sf config-x11 $(TARGET_DIR)/usr/bin/xwifi
endef
endif

define COREP4X_CONFIG_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -DMULTICALL -ffunction-sections -fdata-sections -Wall -Wextra \
		-o $(@D)/corep4x-cfg \
		$(@D)/multicall.c $(@D)/config_tui.c $(@D)/cfg_helper.c $(@D)/sleepd.c \
		$(@D)/wifi_client.c $(@D)/sys_config.c \
		$(TARGET_LDFLAGS) -Wl,--gc-sections
	$(COREP4X_CONFIG_BUILD_X11)
endef

define COREP4X_CONFIG_INSTALL_TARGET_CMDS
	rm -f $(TARGET_DIR)/usr/bin/config-tui \
		$(TARGET_DIR)/usr/sbin/corep4x-sleepd \
		$(TARGET_DIR)/usr/libexec/corep4x-cfg-helper
	$(INSTALL) -D -m 4755 $(@D)/corep4x-cfg $(TARGET_DIR)/usr/libexec/corep4x-cfg
	mkdir -p $(TARGET_DIR)/usr/bin $(TARGET_DIR)/usr/sbin
	ln -sf ../libexec/corep4x-cfg $(TARGET_DIR)/usr/bin/config-tui
	ln -sf ../libexec/corep4x-cfg $(TARGET_DIR)/usr/sbin/corep4x-sleepd
	ln -sf corep4x-cfg $(TARGET_DIR)/usr/libexec/corep4x-cfg-helper
	$(COREP4X_CONFIG_INSTALL_X11)
endef

define COREP4X_CONFIG_PERMISSIONS
	/usr/libexec/corep4x-cfg f 4755 0 0 - - - - -
endef

$(eval $(generic-package))
