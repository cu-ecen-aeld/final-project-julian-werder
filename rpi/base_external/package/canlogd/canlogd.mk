################################################################################
#
# canlogd
#
################################################################################

CANLOGD_VERSION = 1.0
CANLOGD_SITE = $(BR2_EXTERNAL_CANLOG_PATH)/../canlogd
CANLOGD_SITE_METHOD = local
CANLOGD_LICENSE = MIT
# canlogd.c includes canlog.h; a local site copies only canlogd/, so the header comes from the canlog package
CANLOGD_DEPENDENCIES = canlog

define CANLOGD_BUILD_CMDS
	$(MAKE) $(TARGET_CONFIGURE_OPTS) -C $(@D) CANLOG_INC=$(CANLOG_DIR)
endef

define CANLOGD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/canlogd $(TARGET_DIR)/usr/bin/canlogd
	$(INSTALL) -D -m 0755 $(@D)/canloss $(TARGET_DIR)/usr/bin/canloss
endef

$(eval $(generic-package))
