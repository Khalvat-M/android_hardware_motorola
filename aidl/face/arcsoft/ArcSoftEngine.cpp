
#include "ArcSoftEngine.h"

#include <dlfcn.h>
#include <limits>

namespace motorola::face {
namespace {

template <typename T>
bool resolveSymbol(void* handle, const char* name, T* output) {
    if (handle == nullptr || name == nullptr || output == nullptr) {
        return false;
    }

    *output = reinterpret_cast<T>(dlsym(handle, name));
    return *output != nullptr;
}

bool calculateNv21Size(
        uint32_t width,
        uint32_t height,
        uint32_t stride,
        size_t* ySize,
        size_t* totalSize) {
    if (ySize == nullptr || totalSize == nullptr ||
            width == 0 || height == 0 ||
            (width & 1U) != 0 || (height & 1U) != 0 ||
            stride < width) {
        return false;
    }

    constexpr size_t maxSize = std::numeric_limits<size_t>::max();

    if (static_cast<size_t>(height) > maxSize / stride) {
        return false;
    }

    *ySize = static_cast<size_t>(stride) * height;

    const size_t uvRows = height / 2;

    if (uvRows > (maxSize - *ySize) / stride) {
        return false;
    }

    *totalSize = *ySize + static_cast<size_t>(stride) * uvRows;
    return true;
}

}  // namespace

ArcSoftEngine::~ArcSoftEngine() {
    shutdown();
}

bool ArcSoftEngine::loadSymbols() {
    return resolveSymbol(
                   mFaceHandle, "ARC_FI_Init", &mInit) &&
           resolveSymbol(
                   mFaceHandle, "ARC_FI_Uninit", &mUninit) &&
           resolveSymbol(
                   mFaceHandle, "ARC_FI_Reset", &mReset) &&
           resolveSymbol(
                   mFaceHandle, "ARC_FI_SetProcessDataType",
                   &mSetProcessDataType) &&
           resolveSymbol(
                   mFaceHandle, "ARC_FI_SetDeviceUniqueTag",
                   &mSetDeviceUniqueTag) &&
           resolveSymbol(
                   mFaceHandle, "ARC_FI_DetectFace", &mDetectFace);
}

bool ArcSoftEngine::initialize(
        const std::string& libraryPath,
        const std::string& mpbasePath,
        const std::string& deviceTag) {
    std::lock_guard<std::mutex> lock(mMutex);

    if (mContext != nullptr) {
        return true;
    }

    // Clean up resources left by an earlier failed initialization.
    shutdownLocked();

    mMpbaseHandle = dlopen(
            mpbasePath.c_str(), RTLD_NOW | RTLD_GLOBAL);
    if (mMpbaseHandle == nullptr) {
        shutdownLocked();
        return false;
    }

    mFaceHandle = dlopen(
            libraryPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (mFaceHandle == nullptr) {
        shutdownLocked();
        return false;
    }

    if (!loadSymbols()) {
        shutdownLocked();
        return false;
    }

    const int initStatus = mInit(&mContext, 1);
    if (initStatus != 0 || mContext == nullptr) {
        shutdownLocked();
        return false;
    }

    if (mSetProcessDataType(mContext, 1) != 0) {
        shutdownLocked();
        return false;
    }

    if (!deviceTag.empty()) {
        if (deviceTag.size() >
                static_cast<size_t>(
                        std::numeric_limits<int>::max())) {
            shutdownLocked();
            return false;
        }

        const int tagLength = static_cast<int>(deviceTag.size());

        if (mSetDeviceUniqueTag(
                    mContext,
                    deviceTag.c_str(),
                    tagLength) != 0) {
            shutdownLocked();
            return false;
        }
    }

    return true;
}

void ArcSoftEngine::shutdownLocked() {
    if (mContext != nullptr && mUninit != nullptr) {
        mUninit(&mContext);
        mContext = nullptr;
    }

    if (mFaceHandle != nullptr) {
        dlclose(mFaceHandle);
        mFaceHandle = nullptr;
    }

    if (mMpbaseHandle != nullptr) {
        dlclose(mMpbaseHandle);
        mMpbaseHandle = nullptr;
    }

    mInit = nullptr;
    mUninit = nullptr;
    mReset = nullptr;
    mSetProcessDataType = nullptr;
    mSetDeviceUniqueTag = nullptr;
    mDetectFace = nullptr;
}

void ArcSoftEngine::shutdown() {
    std::lock_guard<std::mutex> lock(mMutex);
    shutdownLocked();
}

bool ArcSoftEngine::detectNv21(
        const uint8_t* data,
        size_t size,
        uint32_t width,
        uint32_t height,
        uint32_t stride,
        ArcSoftDetectResult* result) {
    if (data == nullptr || result == nullptr) {
        return false;
    }

    size_t ySize = 0;
    size_t requiredSize = 0;

    if (!calculateNv21Size(
                width, height, stride,
                &ySize, &requiredSize)) {
        return false;
    }

    if (size < requiredSize ||
            width > static_cast<uint32_t>(
                    std::numeric_limits<int32_t>::max()) ||
            height > static_cast<uint32_t>(
                    std::numeric_limits<int32_t>::max()) ||
            stride > static_cast<uint32_t>(
                    std::numeric_limits<int32_t>::max())) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mMutex);

    if (mContext == nullptr || mDetectFace == nullptr) {
        return false;
    }

    ArcImage image{};
    image.type = 0x802;
    image.width = static_cast<int32_t>(width);
    image.height = static_cast<int32_t>(height);

    image.y = const_cast<uint8_t*>(data);
    image.uv = const_cast<uint8_t*>(data + ySize);

    image.yStride = static_cast<int32_t>(stride);
    image.uvStride = static_cast<int32_t>(stride);

    *result = {};

    // Do not reset the SDK context after every frame.
    // Reset cadence must be verified separately.
    const int detectStatus =
            mDetectFace(mContext, &image, result);

    return detectStatus == 0;
}

bool ArcSoftEngine::reset() {
    std::lock_guard<std::mutex> lock(mMutex);

    if (mContext == nullptr || mReset == nullptr) {
        return false;
    }

    return mReset(mContext) == 0;
}

bool ArcSoftEngine::isInitialized() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mContext != nullptr;
}

}  // namespace motorola::face

