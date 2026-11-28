#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

SEPOLICY_PLATFORM := $(subst device/qcom/sepolicy_vndr/,,$(SEPOLICY_PATH))

BOARD_VENDOR_SEPOLICY_DIRS += \
    hardware/motorola/sepolicy/qti/vendor

# The vendor face engine is labelled vendor_biometricsface_exec, which is QTI's
# type and only exists on the TARGET_BOARD_PLATFORM values whose qva policy
# defines it (lahaina, taro, kalama, ...). holi - the sm6375/sm4350/sm4375
# family - defines no such type, so an unconditional label would make those
# products' vendor policy fail checkfc on an unknown type. Keep the label in its
# own directory and add it only where QTI ships that type's
# hal_biometricsface.te.
FACE_ENGINE_QVA_DIR := $(if $(TARGET_SEPOLICY_DIR),$(TARGET_SEPOLICY_DIR),$(TARGET_BOARD_PLATFORM))
FACE_ENGINE_QTI_DIR := $(TOP)/device/qcom/sepolicy_vndr/$(SEPOLICY_PLATFORM)/qva/vendor/$(FACE_ENGINE_QVA_DIR)
ifneq (,$(wildcard $(FACE_ENGINE_QTI_DIR)/hal_biometricsface.te))
BOARD_VENDOR_SEPOLICY_DIRS += \
    hardware/motorola/sepolicy/qti/vendor-face-engine
else ifeq ($(TARGET_BOARD_PLATFORM),holi)
# holi has no vendor_biometricsface, so the engine gets the equivalent
# hal_face_engine domain and label from this directory instead.
BOARD_VENDOR_SEPOLICY_DIRS += \
    hardware/motorola/sepolicy/qti/vendor-face-engine-holi
endif

SYSTEM_EXT_PRIVATE_SEPOLICY_DIRS += \
    hardware/motorola/sepolicy/qti/private

SYSTEM_EXT_PUBLIC_SEPOLICY_DIRS += \
    hardware/motorola/sepolicy/qti/public

ifneq ($(SEPOLICY_PLATFORM), legacy-um)
BOARD_VENDOR_SEPOLICY_DIRS += \
    hardware/motorola/sepolicy/qti/vendor/common-um

SYSTEM_EXT_PRIVATE_SEPOLICY_DIRS += \
    hardware/motorola/sepolicy/qti/private/common-um

SYSTEM_EXT_PUBLIC_SEPOLICY_DIRS += \
    hardware/motorola/sepolicy/qti/public/common-um
endif
