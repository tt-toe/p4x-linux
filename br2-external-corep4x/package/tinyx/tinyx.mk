################################################################################
#
# tinyx (Xfbdev)
#
################################################################################

TINYX_VERSION = feab72ca891bc04b18763763e15ee4e532369cdf
TINYX_SITE = $(call github,tinycorelinux,tinyx,$(TINYX_VERSION))
# MIT for the X.Org code base, GPL-3.0 for the TinyX changes (README).
TINYX_LICENSE = MIT, GPL-3.0
TINYX_LICENSE_FILES = COPYING
TINYX_AUTORECONF = YES
TINYX_DEPENDENCIES = host-pkgconf host-flex host-bison \
	xorgproto xlib_libXfont xlib_libfontenc xlib_libXtst xlib_xtrans

# Old X.Org code: unprototyped "()" function pointers (C23 reads them as
# "no arguments"), "FooInit(INITARGS)" without the definition from
# mi/miinitext.c, and K&R leftovers that GCC >= 14 turns into errors.
TINYX_CONF_ENV = CFLAGS="$(TARGET_CFLAGS) -O2 -std=gnu17 -DINITARGS=void \
	-Wno-error=implicit-int -Wno-error=implicit-function-declaration \
	-Wno-error=incompatible-pointer-types -Wno-error=int-conversion"

TINYX_CONF_OPTS = \
	--disable-xvesa \
	--enable-xfbdev \
	--disable-xdmcp \
	--disable-xdm-auth-1 \
	--with-fontdir=/usr/share/fonts/X11 \
	--with-default-font-path=/usr/share/fonts/X11/misc/

define TINYX_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/kdrive/fbdev/Xfbdev $(TARGET_DIR)/usr/bin/Xfbdev
	ln -sf Xfbdev $(TARGET_DIR)/usr/bin/X
endef

$(eval $(autotools-package))
