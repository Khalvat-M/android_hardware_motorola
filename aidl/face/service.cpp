/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "android.hardware.biometrics.face-service.motorola"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "ArcFiProbe.h"
#include "Face.h"

using aidl::android::hardware::biometrics::face::Face;

int main(int argc, char** argv) {
    // The ArcSoft prove-out is a service of its own so it can be run on demand:
    //   adb root && adb shell setprop ctl.start vendor.face-arcprobe-motorola
    // It only logs, and it is a no-op on devices that do not ship
    // libarcsoft_faceid.so, so the exit status stays 0 either way.
    if (argc > 1 && std::strcmp(argv[1], "--probe") == 0) {
        aidl::android::hardware::biometrics::face::arcfi::probe();
        return 0;
    }

    ABinderProcess_setThreadPoolMaxThreadCount(0);

    std::shared_ptr<Face> face = ndk::SharedRefBase::make<Face>();
    if (!face->init()) {
        // No vendor face engine: leave the AIDL instance unregistered so the
        // framework does not advertise face unlock on this device.
        LOG(ERROR) << "No vendor face HAL found, not registering";
        return 0;
    }

    const std::string instance = std::string(Face::descriptor) + "/default";
    binder_status_t status = AServiceManager_addService(face->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK) << "Failed to add " << instance;

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // should not reach
}
