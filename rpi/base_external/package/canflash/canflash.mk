################################################################################
#
# canflash
#
################################################################################

CANFLASH_VERSION = 1.0
CANFLASH_SITE = $(BR2_EXTERNAL_CANLOG_PATH)/../canflash
CANFLASH_SITE_METHOD = local
CANFLASH_LICENSE = MIT

# common/blproto is outside the site, so copy it into the build dir (the Makefile looks for $(@D)/blproto)
define CANFLASH_COPY_BLPROTO
	mkdir -p $(@D)/blproto
	cp $(BR2_EXTERNAL_CANLOG_PATH)/../../common/blproto/*.[ch] $(@D)/blproto/
endef
CANFLASH_POST_RSYNC_HOOKS += CANFLASH_COPY_BLPROTO

define CANFLASH_BUILD_CMDS
	$(MAKE) $(TARGET_CONFIGURE_OPTS) -C $(@D) canflash
endef

define CANFLASH_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/canflash $(TARGET_DIR)/usr/bin/canflash
endef

$(eval $(generic-package))
