################################################################################
# fb-painter
################################################################################

FB_PAINTER_VERSION = 1.0.0
FB_PAINTER_SITE = $(BR2_EXTERNAL_EMBEDDED_LAB_PATH)/projects/fb-painter
FB_PAINTER_SITE_METHOD = local

define FB_PAINTER_BUILD_CMDS
	$(TARGET_CXX) $(TARGET_CXXFLAGS) $(TARGET_LDFLAGS) -std=c++23 -pthread \
		-o $(@D)/fb-painter $(@D)/src/fb-painter.cpp
	$(TARGET_CXX) $(TARGET_CXXFLAGS) $(TARGET_LDFLAGS) -std=c++23 \
		-o $(@D)/fb-painter-calibrate $(@D)/src/calibrate.cpp
endef

define FB_PAINTER_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/fb-painter $(TARGET_DIR)/usr/bin/fb-painter
	$(INSTALL) -D -m 0755 $(@D)/fb-painter-calibrate $(TARGET_DIR)/usr/bin/fb-painter-calibrate
	rm -f $(TARGET_DIR)/usr/bin/fb-painter-calibration
endef

$(eval $(generic-package))
