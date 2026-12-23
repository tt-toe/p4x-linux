################################################################################
#
# st (suckless simple terminal)
#
################################################################################

ST_VERSION = 0.9.2
ST_SOURCE = st-$(ST_VERSION).tar.gz
ST_SITE = https://dl.suckless.org/st
ST_LICENSE = MIT
ST_LICENSE_FILES = LICENSE
ST_DEPENDENCIES = host-pkgconf xlib_libX11 xlib_libXft fontconfig freetype \
	xfont_font-misc-misc

# Japanese input (0002-japanese-input.patch)
define ST_COPY_SKK
	cp $(ST_PKGDIR)/skk.c $(ST_PKGDIR)/skk.h $(@D)/
endef
ST_PRE_BUILD_HOOKS += ST_COPY_SKK

define ST_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) \
		CC="$(TARGET_CC)" \
		PREFIX=/usr \
		X11INC="$(STAGING_DIR)/usr/include" \
		X11LIB="$(STAGING_DIR)/usr/lib" \
		PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)" \
		CFLAGS="$(TARGET_CFLAGS) -DVERSION=\\\"$(ST_VERSION)\\\" -D_XOPEN_SOURCE=600 -I$(STAGING_DIR)/usr/include -I$(STAGING_DIR)/usr/include/freetype2" \
		LDFLAGS="$(TARGET_LDFLAGS) `$(PKG_CONFIG_HOST_BINARY) --libs x11 xft fontconfig freetype2` -lm -lrt -lutil"
endef

define ST_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/st $(TARGET_DIR)/usr/bin/st
	# Kanji glyphs, 18 pixels wide = two cells of DejaVu Sans Mono 15. Not
	# compressed, so that FreeType can map the file instead of unpacking it.
	mkdir -p $(TARGET_DIR)/usr/share/fonts/ja
	gzip -dc $(TARGET_DIR)/usr/share/fonts/X11/misc/18x18ja.pcf.gz \
		> $(TARGET_DIR)/usr/share/fonts/ja/18x18ja.pcf
endef

$(eval $(generic-package))
