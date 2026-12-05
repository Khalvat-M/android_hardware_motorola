/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <functional>
#include <memory>

#include "core/Nv21.h"

namespace aidl::android::hardware::biometrics::face {

// A producer of unrotated NV21 frames from the front camera.
//
// Contract: start() returns once frames are flowing (or false if the camera
// cannot be opened); the callback is invoked on the source's own thread and
// must not block; stop() returns only after the last callback has returned, so
// it is safe to destroy whatever the callback captured right after.
class FrameSource {
  public:
    using Callback = std::function<void(motoface::Nv21Frame&&)>;

    virtual ~FrameSource() = default;
    virtual bool start(Callback callback) = 0;
    virtual void stop() = 0;
};

// Returns the camera backed source for this device, or nullptr when none is
// available (the HAL then reports HW_UNAVAILABLE for enroll/authenticate).
//
// Today the only implementation is the debug DirectoryFrameSource, enabled on
// ro.debuggable builds. The camera provider backed source is the next work
// item; see README.md ("Camera backend").
std::unique_ptr<FrameSource> createFrameSource();

}  // namespace aidl::android::hardware::biometrics::face
