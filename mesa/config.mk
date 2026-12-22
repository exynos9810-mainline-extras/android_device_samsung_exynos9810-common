# SPDX-License-Identifier: Apache-2.0

EXYNOS9810_MESA_LIBRARIES := libEGL_mesa libGLESv1_CM_mesa libGLESv2_mesa libgallium_dri
EXYNOS9810_MESA_PREBUILTS := $(foreach arch,arm arm64,\
    $(addprefix device/samsung/exynos9810-common/mesa/prebuilt/$(arch)/,\
        $(addsuffix .so,$(EXYNOS9810_MESA_LIBRARIES))))
EXYNOS9810_MESA_READY := $(if $(filter-out $(wildcard $(EXYNOS9810_MESA_PREBUILTS)),$(EXYNOS9810_MESA_PREBUILTS)),false,true)
