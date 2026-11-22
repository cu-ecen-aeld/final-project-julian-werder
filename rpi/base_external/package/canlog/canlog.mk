################################################################################
#
# canlog
#
################################################################################

CANLOG_VERSION = 1.0
CANLOG_SITE = $(BR2_EXTERNAL_CANLOG_PATH)/../canlog
CANLOG_SITE_METHOD = local
CANLOG_LICENSE = GPL-2.0

# The module itself is built and installed by the kernel-module hooks. Also
# install canlog-dump, the reader used to check /dev/canlog on the target, and
# canlogctl, which shows the counters and sets the filters.
define CANLOG_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -o $(@D)/test/canlog-dump $(@D)/test/canlog-dump.c
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -o $(@D)/canlogctl $(@D)/canlogctl.c
endef

define CANLOG_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/test/canlog-dump $(TARGET_DIR)/usr/bin/canlog-dump
	$(INSTALL) -D -m 0755 $(@D)/canlogctl $(TARGET_DIR)/usr/bin/canlogctl
endef

$(eval $(kernel-module))
$(eval $(generic-package))
