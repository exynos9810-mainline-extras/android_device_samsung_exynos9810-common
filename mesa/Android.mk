# SPDX-License-Identifier: Apache-2.0

LOCAL_PATH := $(call my-dir)

ifeq ($(TARGET_EXYNOS9810_DRM_GRAPHICS),true)
include $(LOCAL_PATH)/config.mk
ifeq ($(EXYNOS9810_MESA_READY),true)

define exynos9810-mesa-prebuilt
include $(CLEAR_VARS)
LOCAL_MODULE := $(1)
LOCAL_MODULE_CLASS := SHARED_LIBRARIES
LOCAL_MODULE_SUFFIX := .so
LOCAL_MODULE_RELATIVE_PATH := egl
LOCAL_VENDOR_MODULE := true
LOCAL_MULTILIB := both
LOCAL_SRC_FILES_arm := prebuilt/arm/$(1).so
LOCAL_SRC_FILES_arm64 := prebuilt/arm64/$(1).so
LOCAL_SHARED_LIBRARIES := $(2)
LOCAL_LICENSE_KINDS := SPDX-license-identifier-MIT
LOCAL_LICENSE_CONDITIONS := notice
LOCAL_NOTICE_FILE := external/mesa3d/LICENSE
include $(BUILD_PREBUILT)
endef

$(eval $(call exynos9810-mesa-prebuilt,libgallium_dri,libdrm libz libcutils liblog libsync libc++))
$(eval $(call exynos9810-mesa-prebuilt,libEGL_mesa,libgallium_dri libcutils libhardware liblog libsync libnativewindow libdrm libui libc++))
$(eval $(call exynos9810-mesa-prebuilt,libGLESv1_CM_mesa,libgallium_dri))
$(eval $(call exynos9810-mesa-prebuilt,libGLESv2_mesa,libgallium_dri))

endif
endif
