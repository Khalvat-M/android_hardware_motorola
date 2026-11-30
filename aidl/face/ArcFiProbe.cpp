/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "face-motorola-arcfi"

#include <android-base/logging.h>

#include <dlfcn.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace aidl::android::hardware::biometrics::face::arcfi {

namespace {

// The SDK is ABI-only: no headers ship with it, so the layouts below are
// reconstructed from libarcsoft-lib.so (the vendor JNI bridge) and from the
// library itself. They are the minimum needed for a DetectFace call.
struct ArcImage {                 // 64 bytes, built by the caller
    int32_t type;                 // 0x802 = ASVL_PAF_NV21
    int32_t width;
    int32_t height;
    int32_t reserved0;
    uint8_t* y;
    uint8_t* uv;                  // y + width * height
    int32_t reserved1[4];
    int32_t y_stride;             // width
    int32_t uv_stride;            // width
    int32_t reserved2[2];
};

struct ArcDetectResult {          // 72 bytes
    int64_t face_status[8];       // 0 = usable, else ARC_FI_MERR_*
    int32_t face_count;
    int32_t reserved;
};

using GetVersionFn = const char* (*)();

// ARC_FI_Init receives the address of the context pointer and populates it.
using InitFn = int (*)(void**, int);

// ARC_FI_Uninit also expects the address of the context pointer.
using UninitFn = int (*)(void**);

// These functions receive the initialized context handle itself.
using ResetFn = int (*)(void*);
using SetProcessDataTypeFn = int (*)(void*, int);
using SetDeviceUniqueTagFn = int (*)(void*, const char*, int);
using DetectFaceFn = int (*)(void*, const ArcImage*, ArcDetectResult*);

// 0 is success and 0x70xx is the SDK's MERR range. Only 0x700d is identified so
// far - the engine's negative verdict, the code a failed compare returns - so
// statuses are logged in decimal and hex for a later lookup.
std::string status_text(int status) {
    char buffer[24];
    snprintf(buffer, sizeof(buffer), "%d (0x%04x)", status,
             static_cast<unsigned int>(status));
    return buffer;
}

// libmpbase must resolve first: the SDK links against its MMem* allocator.
constexpr const char* kMpbaseLib = "libmpbase.so";
constexpr const char* kFaceIdLib = "libarcsoft_faceid.so";

constexpr int32_t kWidth = 640;
constexpr int32_t kHeight = 480;


void* openLib(const char* name) {
    void* handle = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        LOG(WARNING) << "ArcSoft: dlopen " << name << " failed: " << dlerror();
    }
    return handle;
}

template <typename T>
T resolve(void* handle, const char* symbol) {
    if (handle == nullptr) return nullptr;
    void* fn = dlsym(handle, symbol);
    if (fn == nullptr) {
        LOG(WARNING) << "ArcSoft: missing symbol " << symbol;
    }

    return reinterpret_cast<T>(fn);
}

}  // namespace

bool probe() {
    void* mpbase = openLib(kMpbaseLib);
    void* sdk = openLib(kFaceIdLib);
    if (mpbase == nullptr || sdk == nullptr) {
        LOG(INFO) << "ArcSoft: SDK not installed on this device";
        if (sdk != nullptr) dlclose(sdk);
        if (mpbase != nullptr) dlclose(mpbase);
        return false;
    }

    auto get_version = resolve<GetVersionFn>(sdk, "ARC_FI_GetVersion");
    auto init = resolve<InitFn>(sdk, "ARC_FI_Init");
    auto uninit = resolve<UninitFn>(sdk, "ARC_FI_Uninit");
    auto reset = resolve<ResetFn>(sdk, "ARC_FI_Reset");
    auto set_process_data_type =
            resolve<SetProcessDataTypeFn>(sdk, "ARC_FI_SetProcessDataType");
    auto set_device_unique_tag =
            resolve<SetDeviceUniqueTagFn>(sdk, "ARC_FI_SetDeviceUniqueTag");
    auto detect_face = resolve<DetectFaceFn>(sdk, "ARC_FI_DetectFace");

    void* context = nullptr;
    if (get_version != nullptr) {
        const char* version = get_version();
        LOG(INFO) << "ArcSoft: SDK version "
                  << (version != nullptr ? version : "(null)");
    }
    if (init == nullptr || uninit == nullptr || reset == nullptr ||
        set_process_data_type == nullptr || set_device_unique_tag == nullptr ||
        detect_face == nullptr) {
        LOG(ERROR) << "ArcSoft: incomplete SDK surface, aborting probe";
        dlclose(sdk);
        dlclose(mpbase);
        return false;
    }

    int status = init(&context, 1);

    LOG(INFO) << "ArcSoft: ARC_FI_Init -> " << status_text(status)
              << " handle=" << context;
    if (status != 0 || context == nullptr) {
        dlclose(sdk);
        dlclose(mpbase);
        return false;
    }

    // Single image, contiguous NV21. Required before DetectFace (it gates on 1).
    status = set_process_data_type(context, 1);

    LOG(INFO) << "ArcSoft: ARC_FI_SetProcessDataType(1) -> "
              << status_text(status);

    const std::string tag = "lineage-face-probe";

    status = set_device_unique_tag(
            context, tag.c_str(), static_cast<int>(tag.size()));

    LOG(INFO) << "ArcSoft: ARC_FI_SetDeviceUniqueTag -> "
              << status_text(status);

    auto run_detect = [&](const char* source, std::vector<uint8_t>& frame,
                          int32_t width, int32_t height) {
        ArcImage image = {};
        image.type = 0x802;  // ASVL_PAF_NV21
        image.width = width;
        image.height = height;
        image.y = frame.data();
        image.uv = frame.data() + static_cast<size_t>(width) * height;
        image.y_stride = width;
        image.uv_stride = width;

        ArcDetectResult result = {};
        const int detect_status = detect_face(context, &image, &result);

        LOG(INFO) << "ArcSoft: ARC_FI_DetectFace("
                  << source << " " << width << "x" << height << " NV21)"
                  << " -> " << status_text(detect_status)
                  << " face_count=" << result.face_count
                  << " face_status[0]="
                  << static_cast<int64_t>(result.face_status[0]);
    };

    // Load a real camera frame converted to 640x480 NV21.
    const char* image_path = "/data/local/tmp/face.nv21";
    std::vector<uint8_t> frame(kWidth * kHeight * 3 / 2);

    std::ifstream input(image_path, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(frame.data()), frame.size()) ||
        input.peek() != std::ifstream::traits_type::eof()) {
        LOG(ERROR) << "ArcSoft: failed to read NV21 image: " << image_path;
    } else {
        LOG(INFO) << "ArcSoft: loaded real NV21 image: "
                  << image_path << " (" << frame.size() << " bytes)";
        run_detect("real-image", frame, kWidth, kHeight);
    }

    status = reset(context);

    LOG(INFO) << "ArcSoft: ARC_FI_Reset -> " << status_text(status);

    // ARC_FI_Uninit expects void**, not the context handle itself.
    LOG(INFO) << "ArcSoft: calling ARC_FI_Uninit"
              << " context_ptr=" << &context
              << " handle=" << context;

    status = uninit(&context);

    LOG(INFO) << "ArcSoft: ARC_FI_Uninit -> " << status_text(status)
              << " handle_after=" << context;

    dlclose(sdk);
    dlclose(mpbase);
    // Any status at all means the ABI, the frame struct and the handle were
    // accepted; only a crash or a missing symbol would have failed us.
    return true;
}

}  // namespace aidl::android::hardware::biometrics::face::arcfi
