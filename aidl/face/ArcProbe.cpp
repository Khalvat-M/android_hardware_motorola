/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// Entry point of the standalone ArcSoft probe, so a device that ships the SDK
// but has no face engine (rtwo) can run it without the AIDL HAL. The probe only
// logs, so the exit status stays 0 whether or not the libraries are installed.
#include "ArcFiProbe.h"

int main() {
    aidl::android::hardware::biometrics::face::arcfi::probe();
    return 0;
}
