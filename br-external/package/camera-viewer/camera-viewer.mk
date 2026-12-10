################################################################################
# camera-viewer
################################################################################

CAMERA_VIEWER_VERSION = 1.0
CAMERA_VIEWER_SITE = $(BR2_EXTERNAL_EMBEDDED_LAB_PATH)/board/rpi0_2w/camera_viewer/src
CAMERA_VIEWER_SITE_METHOD = local
CAMERA_VIEWER_DEPENDENCIES = cpp-httplib

define CAMERA_VIEWER_BUILD_CMDS
	$(TARGET_CXX) $(TARGET_CXXFLAGS) $(TARGET_LDFLAGS) -std=c++23 -pthread \
		-I$(STAGING_DIR)/usr/include \
		-o $(@D)/camera-web $(@D)/camera-web.cpp
	$(TARGET_CXX) $(TARGET_CXXFLAGS) $(TARGET_LDFLAGS) -std=c++23 \
		-o $(@D)/camera-wifi $(@D)/camera-wifi.cpp
endef

define CAMERA_VIEWER_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/camera-web $(TARGET_DIR)/usr/bin/camera-web
	$(INSTALL) -D -m 0755 $(@D)/camera-wifi $(TARGET_DIR)/usr/bin/camera-wifi
endef

$(eval $(generic-package))
