################################################################################
#
# dwm (suckless dynamic window manager)
#
################################################################################

DWM_VERSION = 6.5
DWM_SOURCE = dwm-$(DWM_VERSION).tar.gz
DWM_SITE = https://dl.suckless.org/dwm
DWM_LICENSE = MIT
DWM_LICENSE_FILES = LICENSE
DWM_DEPENDENCIES = host-pkgconf xlib_libX11 xlib_libXft fontconfig freetype

define DWM_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) \
		CC="$(TARGET_CC)" \
		PREFIX=/usr \
		X11INC="$(STAGING_DIR)/usr/include" \
		X11LIB="$(STAGING_DIR)/usr/lib" \
		FREETYPEINC="$(STAGING_DIR)/usr/include/freetype2" \
		XINERAMALIBS="" \
		XINERAMAFLAGS="" \
		CFLAGS="$(TARGET_CFLAGS) -std=c99 -D_DEFAULT_SOURCE -D_BSD_SOURCE -D_XOPEN_SOURCE=700L -DVERSION=\\\"$(DWM_VERSION)\\\" -I$(STAGING_DIR)/usr/include -I$(STAGING_DIR)/usr/include/freetype2" \
		LDFLAGS="$(TARGET_LDFLAGS) `$(PKG_CONFIG_HOST_BINARY) --libs x11 xft fontconfig`"
endef

define DWM_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/dwm $(TARGET_DIR)/usr/bin/dwm
endef

$(eval $(generic-package))
