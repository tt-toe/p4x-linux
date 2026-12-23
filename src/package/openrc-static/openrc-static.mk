################################################################################
#
# openrc-static
#
################################################################################

OPENRC_STATIC_VERSION = 0.56
OPENRC_STATIC_SITE = https://github.com/OpenRC/openrc/archive/$(OPENRC_STATIC_VERSION)
OPENRC_STATIC_SOURCE = openrc-$(OPENRC_STATIC_VERSION).tar.gz
OPENRC_STATIC_LICENSE = BSD-2-Clause
OPENRC_STATIC_LICENSE_FILES = LICENSE
OPENRC_STATIC_DEPENDENCIES = busybox libcap

OPENRC_STATIC_CONF_OPTS = \
	-Dos=Linux \
	-Daudit=disabled \
	-Dselinux=disabled \
	-Dpam=false \
	-Dpkgconfig=false \
	-Dbash-completions=false \
	-Dzsh-completions=false

OPENRC_STATIC_STAGE = $(@D)/corep4x-stage
OPENRC_STATIC_RC = usr/libexec/rc

# A static-pie copy of libc, librc and libeinfo in every tool would not fit the
# 3 MiB SquashFS slot (nor the page cache of a 32 MiB board), so all tools are
# linked into one binary that dispatches on argv[0], like BusyBox.
define OPENRC_STATIC_LINK_MULTICALL
	$(TARGET_MAKE_ENV) sh $(OPENRC_STATIC_PKGDIR)/link-multicall.sh \
		$(@D)/buildroot-build $(@D)/rc-multicall \
		"$(TARGET_CC) $(TARGET_CFLAGS)" "$(TARGET_LD)" "$(TARGET_OBJCOPY)" \
		"$(TARGET_LDFLAGS) -L$(STAGING_DIR)/usr/lib"
endef
OPENRC_STATIC_POST_BUILD_HOOKS += OPENRC_STATIC_LINK_MULTICALL

OPENRC_STATIC_RC_BIN = checkpath fstabinfo is_newer_than is_older_than kill_all \
	mountinfo service_get_value service_set_value get_options \
	save_options service_starting service_started service_stopping \
	service_stopped service_inactive service_wasinactive service_hotplugged \
	service_started_daemon service_crashed rc-depend shell_var einfo einfon ewarn ewarnn eerror eerrorn \
	ebegin eend ewend eindent eoutdent esyslog eval_ecolors ewaitfile veinfo \
	vewarn vebegin veend vewend veindent veoutdent
OPENRC_STATIC_RC_SBIN = rc-abort mark_service_starting mark_service_started \
	mark_service_inactive mark_service_stopping mark_service_stopped \
	mark_service_failed
OPENRC_STATIC_TOOLS = sbin/openrc sbin/openrc-run sbin/start-stop-daemon \
	sbin/rc-service sbin/rc-update bin/rc-status \
	$(addprefix $(OPENRC_STATIC_RC)/bin/,$(OPENRC_STATIC_RC_BIN)) \
	$(addprefix $(OPENRC_STATIC_RC)/sbin/,$(OPENRC_STATIC_RC_SBIN))

define OPENRC_STATIC_INSTALL_TARGET_CMDS
	rm -rf $(OPENRC_STATIC_STAGE) $(TARGET_DIR)/$(OPENRC_STATIC_RC)
	$(TARGET_MAKE_ENV) DESTDIR=$(OPENRC_STATIC_STAGE) $(NINJA) $(NINJA_OPTS) \
		-C $(@D)/buildroot-build install
	mkdir -p $(TARGET_DIR)/$(OPENRC_STATIC_RC)/bin $(TARGET_DIR)/$(OPENRC_STATIC_RC)/sbin \
		$(TARGET_DIR)/$(OPENRC_STATIC_RC)/sh $(TARGET_DIR)/etc/init.d
	$(INSTALL) -m 0755 $(@D)/rc-multicall $(TARGET_DIR)/$(OPENRC_STATIC_RC)/rc-multicall
	for f in $(OPENRC_STATIC_TOOLS); do \
		ln -sf /$(OPENRC_STATIC_RC)/rc-multicall $(TARGET_DIR)/$$f || exit 1; \
	done
	cp -a $(OPENRC_STATIC_STAGE)/$(OPENRC_STATIC_RC)/sh/. $(TARGET_DIR)/$(OPENRC_STATIC_RC)/sh/
	ln -sf /$(OPENRC_STATIC_RC)/sh/functions.sh $(TARGET_DIR)/etc/init.d/functions.sh
	$(INSTALL) -m 0755 $(OPENRC_STATIC_STAGE)/etc/init.d/hostname \
		$(OPENRC_STATIC_STAGE)/etc/init.d/killprocs $(TARGET_DIR)/etc/init.d/
endef

$(eval $(meson-package))
