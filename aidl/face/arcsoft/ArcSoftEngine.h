
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

namespace motorola::face {

struct ArcSoftDetectResult {
    int64_t faceStatus[8]{};
    int32_t faceCount = 0;
    int32_t reserved = 0;
};

class ArcSoftEngine {
public:
    // ArcSoft image structure: expected size 64 bytes.
    struct ArcImage {
        int32_t type = 0x802;  // ASVL_PAF_NV21
        int32_t width = 0;
        int32_t height = 0;
        int32_t reserved0 = 0;

        uint8_t* y = nullptr;
        uint8_t* uv = nullptr;

        int32_t reserved1[4]{};

        int32_t yStride = 0;
        int32_t uvStride = 0;

        int32_t reserved2[2]{};
    };

    ArcSoftEngine() = default;
    ~ArcSoftEngine();

    ArcSoftEngine(const ArcSoftEngine&) = delete;
    ArcSoftEngine& operator=(const ArcSoftEngine&) = delete;

    bool initialize(
            const std::string& libraryPath,
            const std::string& mpbasePath,
            const std::string& deviceTag);

    void shutdown();

    bool detectNv21(
            const uint8_t* data,
            size_t size,
            uint32_t width,
            uint32_t height,
            uint32_t stride,
            ArcSoftDetectResult* result);

    // Explicitly reset the ArcSoft SDK context.
    // The caller controls when this operation is performed.
    bool reset();

    bool isInitialized() const;

private:
    using InitFn = int (*)(void**, int);
    using UninitFn = int (*)(void**);
    using ResetFn = int (*)(void*);
    using SetProcessDataTypeFn = int (*)(void*, int);
    using SetDeviceUniqueTagFn = int (*)(void*, const char*, int);
    using DetectFaceFn =
            int (*)(void*, const ArcImage*, ArcSoftDetectResult*);

    bool loadSymbols();

    // Must only be called while mMutex is locked.
    void shutdownLocked();

    mutable std::mutex mMutex;

    void* mMpbaseHandle = nullptr;
    void* mFaceHandle = nullptr;
    void* mContext = nullptr;

    InitFn mInit = nullptr;
    UninitFn mUninit = nullptr;
    ResetFn mReset = nullptr;
    SetProcessDataTypeFn mSetProcessDataType = nullptr;
    SetDeviceUniqueTagFn mSetDeviceUniqueTag = nullptr;
    DetectFaceFn mDetectFace = nullptr;
};

static_assert(sizeof(ArcSoftDetectResult) == 72);
static_assert(sizeof(ArcSoftEngine::ArcImage) == 64);

}  // namespace motorola::face

