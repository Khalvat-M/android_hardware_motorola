#include <aidl/android/hardware/common/NativeHandle.h>
#include <aidl/android/hardware/camera/device/RequestTemplate.h>

#include <inttypes.h>
#include <chrono>
#include <aidl/android/hardware/camera/device/BnCameraDeviceCallback.h>
#include <aidl/android/hardware/camera/device/CameraMetadata.h>
#include <aidl/android/hardware/camera/device/CaptureRequest.h>
#include <aidl/android/hardware/camera/device/CaptureResult.h>
#include <aidl/android/hardware/camera/device/BufferRequest.h>
#include <aidl/android/hardware/camera/device/BufferRequestStatus.h>
#include <aidl/android/hardware/camera/device/BufferStatus.h>
#include <aidl/android/hardware/camera/device/BufferCache.h>
#include <aidl/android/hardware/camera/device/HalStream.h>
#include <aidl/android/hardware/camera/device/ICameraDevice.h>
#include <aidl/android/hardware/camera/device/ICameraDeviceSession.h>
#include <aidl/android/hardware/camera/device/NotifyMsg.h>
#include <aidl/android/hardware/camera/device/PixelFormat.h>
#include <aidl/android/hardware/camera/device/Stream.h>
#include <aidl/android/hardware/camera/device/StreamBuffer.h>
#include <aidl/android/hardware/camera/device/StreamConfiguration.h>
#include <aidl/android/hardware/camera/device/StreamConfigurationMode.h>
#include <aidl/android/hardware/camera/device/StreamType.h>
#include <aidl/android/hardware/camera/provider/ICameraProvider.h>

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/hardware_buffer.h>
#include <vndk/hardware_buffer.h>

#include <cutils/native_handle.h>
#include <sync/sync.h>

#include <log/log.h>

#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "arcsoft/ArcSoftEngine.h"

using aidl::android::hardware::camera::device::BnCameraDeviceCallback;
using aidl::android::hardware::camera::device::BufferCache;
using aidl::android::hardware::camera::device::BufferRequest;
using aidl::android::hardware::camera::device::BufferRequestStatus;
using aidl::android::hardware::camera::device::BufferStatus;
using aidl::android::hardware::camera::device::CameraMetadata;
using aidl::android::hardware::camera::device::CaptureRequest;
using aidl::android::hardware::camera::device::CaptureResult;
using aidl::android::hardware::camera::device::HalStream;
using aidl::android::hardware::camera::device::ICameraDevice;
using aidl::android::hardware::camera::device::ICameraDeviceSession;
using aidl::android::hardware::camera::device::NotifyMsg;
using aidl::android::hardware::camera::device::PixelFormat;
using aidl::android::hardware::camera::device::Stream;
using aidl::android::hardware::camera::device::StreamBuffer;
using aidl::android::hardware::camera::device::StreamBufferRet;
using aidl::android::hardware::camera::device::StreamConfiguration;
using aidl::android::hardware::camera::device::StreamConfigurationMode;
using aidl::android::hardware::camera::device::StreamType;
using aidl::android::hardware::camera::provider::ICameraProvider;

namespace {

constexpr char kProviderName[] =
        "android.hardware.camera.provider.ICameraProvider/vendor_qti/0";

constexpr char kFrontCameraId[] = "device@1.1/vendor_qti/1";

constexpr uint32_t kWidth = 640;
constexpr uint32_t kHeight = 480;
constexpr int32_t kFrameCount = 5;
constexpr int32_t kStreamId = 1;

constexpr char kFaceLibrary[] = "/vendor/lib64/libarcsoft_faceid.so";
constexpr char kMpbaseLibrary[] = "/vendor/lib64/libmpbase.so";
constexpr char kDeviceTag[] = "lineage-face-probe";

#define LOGI(...) ALOGI("[FaceCameraProbe] " __VA_ARGS__)
#define LOGE(...) ALOGE("[FaceCameraProbe] " __VA_ARGS__)

bool waitFence(int fd, const char* name) {
    if (fd < 0) {
        return true;
    }

    const int result = sync_wait(fd, 5000);
    if (result != 0) {
        LOGE("%s fence wait failed: errno=%d (%s)",
             name, errno, strerror(errno));
        return false;
    }

    return true;
}

bool copyNativeHandle(const native_handle_t* source,
                      aidl::android::hardware::common::NativeHandle* target) {
    if (source == nullptr || target == nullptr) {
        return false;
    }

    target->fds.clear();
    target->ints.clear();

    for (int i = 0; i < source->numFds; ++i) {
        const int copiedFd = dup(source->data[i]);
        if (copiedFd < 0) {
            LOGE("dup native handle fd[%d] failed: %s",
                 i, strerror(errno));
            return false;
        }

        target->fds.emplace_back(ndk::ScopedFileDescriptor(copiedFd));
    }

    for (int i = 0; i < source->numInts; ++i) {
        target->ints.push_back(source->data[source->numFds + i]);
    }

    return true;
}

bool convertYuvToNv21(const AHardwareBuffer_Planes& planes,
                      uint32_t width,
                      uint32_t height,
                      std::vector<uint8_t>* output) {
    if (output == nullptr || width == 0 || height == 0 ||
        (width & 1U) != 0 || (height & 1U) != 0 ||
        planes.planeCount < 3) {
        LOGE("Invalid YUV plane layout");
        return false;
    }

    const auto& yPlane = planes.planes[0];
    const auto& uPlane = planes.planes[1];
    const auto& vPlane = planes.planes[2];

    if (yPlane.data == nullptr || uPlane.data == nullptr ||
        vPlane.data == nullptr || yPlane.rowStride < width ||
        uPlane.pixelStride <= 0 || vPlane.pixelStride <= 0) {
        LOGE("Invalid YUV plane pointers or strides");
        return false;
    }

    const size_t ySize = static_cast<size_t>(width) * height;
    const size_t totalSize = ySize + ySize / 2;

    output->resize(totalSize);

    const auto* yData = static_cast<const uint8_t*>(yPlane.data);
    const auto* uData = static_cast<const uint8_t*>(uPlane.data);
    const auto* vData = static_cast<const uint8_t*>(vPlane.data);

    // Copy Y, removing row padding.
    for (uint32_t row = 0; row < height; ++row) {
        memcpy(output->data() + static_cast<size_t>(row) * width,
               yData + static_cast<size_t>(row) * yPlane.rowStride,
               width);
    }

    // NV21 chroma order is V followed by U.
    uint8_t* chroma = output->data() + ySize;

    for (uint32_t row = 0; row < height / 2; ++row) {
        const auto* uRow =
                uData + static_cast<size_t>(row) * uPlane.rowStride;
        const auto* vRow =
                vData + static_cast<size_t>(row) * vPlane.rowStride;

        for (uint32_t col = 0; col < width / 2; ++col) {
            *chroma++ = vRow[static_cast<size_t>(col) *
                             vPlane.pixelStride];
            *chroma++ = uRow[static_cast<size_t>(col) *
                             uPlane.pixelStride];
        }
    }

    return true;
}

struct FrameBuffer {
    AHardwareBuffer* buffer = nullptr;
    uint64_t id = 0;

    FrameBuffer() = default;
    FrameBuffer(const FrameBuffer&) = delete;
    FrameBuffer& operator=(const FrameBuffer&) = delete;

    ~FrameBuffer() {
        if (buffer != nullptr) {
            AHardwareBuffer_release(buffer);
        }
    }
};

class CameraCallback final : public BnCameraDeviceCallback {
public:
    explicit CameraCallback(motorola::face::ArcSoftEngine* engine)
        : mEngine(engine) {}

    void addBuffer(uint64_t id, AHardwareBuffer* buffer) {
        std::lock_guard<std::mutex> lock(mMutex);
        mBuffers[id] = buffer;
    }

    int completedFrames() const {
        std::lock_guard<std::mutex> lock(mMutex);
        return mCompletedFrames;
    }

    bool waitForFrames(int expected, int timeoutMs) {
        std::unique_lock<std::mutex> lock(mMutex);
        return mCondition.wait_for(
                lock, std::chrono::milliseconds(timeoutMs),
                [&] { return mCompletedFrames >= expected || mFailed; });
    }

    ndk::ScopedAStatus notify(const std::vector<NotifyMsg>& messages) override {
        for (const auto& message : messages) {
            LOGI("Camera notify received");
        }
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus processCaptureResult(
            const std::vector<CaptureResult>& results) override {
        for (const auto& result : results) {
            processResult(result);
        }
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus requestStreamBuffers(
            const std::vector<BufferRequest>& requests,
            std::vector<StreamBufferRet>* returns,
            BufferRequestStatus* status) override {
        LOGE("Unexpected requestStreamBuffers call; HAL buffer manager "
             "was not enabled");

        if (returns != nullptr) {
            returns->clear();
        }
        if (status != nullptr) {
            *status = static_cast<BufferRequestStatus>(0);
        }

        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus returnStreamBuffers(
            const std::vector<StreamBuffer>& buffers) override {
        LOGI("returnStreamBuffers: %zu buffers", buffers.size());
        return ndk::ScopedAStatus::ok();
    }

private:
    void processResult(const CaptureResult& result) {
        LOGI("CaptureResult frame=%" PRIu64 " outputBuffers=%zu",
             static_cast<uint64_t>(result.frameNumber),
             result.outputBuffers.size());

        for (const auto& output : result.outputBuffers) {
            if (output.status != BufferStatus::OK) {
                LOGE("Frame %" PRIu64 " returned buffer error",
                     static_cast<uint64_t>(result.frameNumber));
                markFailed();
                continue;
            }

            AHardwareBuffer* buffer = nullptr;
            {
                std::lock_guard<std::mutex> lock(mMutex);
                const auto it = mBuffers.find(output.bufferId);
                if (it != mBuffers.end()) {
                    buffer = it->second;
                }
            }

            if (buffer == nullptr) {
                LOGE("No local buffer for bufferId=%" PRIu64,
                     static_cast<uint64_t>(output.bufferId));
                markFailed();
                continue;
            }

            if (!waitFence(output.releaseFence.get(), "release")) {
                markFailed();
                continue;
            }

            processBuffer(result.frameNumber, buffer);
        }
    }

    void processBuffer(int64_t frameNumber, AHardwareBuffer* buffer) {
        AHardwareBuffer_Planes planes{};
        const int lockResult = AHardwareBuffer_lockPlanes(
                buffer,
                AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN,
                -1,
                nullptr,
                &planes);

        if (lockResult != 0) {
            LOGE("Frame %" PRId64 ": lockPlanes failed: %d",
                 frameNumber, lockResult);
            markFailed();
            return;
        }

        AHardwareBuffer_Desc desc{};
        AHardwareBuffer_describe(buffer, &desc);

        LOGI("Frame %" PRId64
             ": AHB width=%u height=%u stride=%u format=%u"
             " planes=%u",
             frameNumber, desc.width, desc.height, desc.stride,
             desc.format, planes.planeCount);

        std::vector<uint8_t> nv21;
        const bool converted =
                convertYuvToNv21(planes, kWidth, kHeight, &nv21);

        int32_t unlockFence = -1;
        const int unlockResult =
                AHardwareBuffer_unlock(buffer, &unlockFence);

        if (unlockResult != 0) {
            LOGE("Frame %" PRId64 ": unlock failed: %d",
                 frameNumber, unlockResult);
            if (unlockFence >= 0) {
                close(unlockFence);
            }
            markFailed();
            return;
        }

        if (unlockFence >= 0) {
            waitFence(unlockFence, "unlock");
            close(unlockFence);
        }

        if (!converted) {
            LOGE("Frame %" PRId64 ": YUV to NV21 conversion failed",
                 frameNumber);
            markFailed();
            return;
        }

        LOGI("Frame %" PRId64 ": NV21 conversion OK, size=%zu",
             frameNumber, nv21.size());

        motorola::face::ArcSoftDetectResult detection{};
        const bool detected = mEngine->detectNv21(
                nv21.data(), kWidth, kHeight, kWidth, &detection);

        LOGI("Frame %" PRId64
             ": ArcSoft detect=%s faceCount=%d",
             frameNumber, detected ? "true" : "false",
             detection.faceCount);

        for (int i = 0; i < 8; ++i) {
            LOGI("Frame %" PRId64 ": faceStatus[%d]=%" PRId64,
                 frameNumber, i, detection.faceStatus[i]);
        }

        {
            std::lock_guard<std::mutex> lock(mMutex);
            ++mCompletedFrames;
        }
        mCondition.notify_all();
    }

    void markFailed() {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mFailed = true;
        }
        mCondition.notify_all();
    }

    motorola::face::ArcSoftEngine* mEngine = nullptr;

    mutable std::mutex mMutex;
    std::condition_variable mCondition;
    std::map<uint64_t, AHardwareBuffer*> mBuffers;
    int mCompletedFrames = 0;
    bool mFailed = false;
};

}  // namespace

int main() {
    LOGI("========== CAMERA + ARCSOFT CAPTURE PROBE ==========");

    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    // Initialize ArcSoft once. Reuse this context for every captured frame.
    motorola::face::ArcSoftEngine engine;

    if (!engine.initialize(kFaceLibrary, kMpbaseLibrary, kDeviceTag)) {
        LOGE("ArcSoft initialization failed");
        return 1;
    }

    LOGI("ArcSoft initialized");

    // Find the camera provider.
    const auto binder = AServiceManager_checkService(kProviderName);
    if (binder == nullptr) {
        LOGE("Camera provider service not found: %s", kProviderName);
        engine.shutdown();
        return 2;
    }

    const auto provider = ICameraProvider::fromBinder(binder);
    if (provider == nullptr) {
        LOGE("Could not create ICameraProvider");
        engine.shutdown();
        return 3;
    }

    // Open the front camera.
    std::shared_ptr<ICameraDevice> device;
    auto status = provider->getCameraDevice(kFrontCameraId, &device);

    if (!status.isOk() || device == nullptr) {
        LOGE("getCameraDevice failed: %s", status.getDescription().c_str());
        engine.shutdown();
        return 4;
    }

    LOGI("Front camera device obtained");

    auto callback = ndk::SharedRefBase::make<CameraCallback>(&engine);

    std::shared_ptr<ICameraDeviceSession> session;
    status = device->open(callback, &session);

    if (!status.isOk() || session == nullptr) {
        LOGE("Camera open failed: %s", status.getDescription().c_str());
        engine.shutdown();
        return 5;
    }

    LOGI("Camera session opened");

    // Configure one YUV output stream.
    Stream stream{};
    stream.id = kStreamId;
    stream.streamType = StreamType::OUTPUT;
    stream.width = kWidth;
    stream.height = kHeight;
    stream.format = static_cast<PixelFormat>(35);  // YCBCR_420_888
    stream.usage = AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
    stream.dataSpace = 0;
    stream.rotation = 0;

    StreamConfiguration configuration{};
    configuration.streams = {stream};
    configuration.operationMode =
            StreamConfigurationMode::NORMAL_MODE;
    configuration.streamConfigCounter = 1;

    std::vector<HalStream> halStreams;
    status = session->configureStreams(configuration, &halStreams);

    if (!status.isOk() || halStreams.empty()) {
        LOGE("configureStreams failed: %s",
             status.getDescription().c_str());
        session->close();
        engine.shutdown();
        return 6;
    }

    const HalStream& halStream = halStreams[0];

    LOGI("Stream configured:");
    LOGI("  id=%d", halStream.id);
    LOGI("  overrideFormat=%d",
         static_cast<int32_t>(halStream.overrideFormat));
    LOGI("  producerUsage=0x%" PRIx64,
         static_cast<uint64_t>(halStream.producerUsage));
    LOGI("  consumerUsage=0x%" PRIx64,
         static_cast<uint64_t>(halStream.consumerUsage));
    LOGI("  maxBuffers=%d", halStream.maxBuffers);
    LOGI("  enableHalBufferManager=%s",
         halStream.enableHalBufferManager ? "true" : "false");

    if (halStream.enableHalBufferManager) {
        LOGE("HAL buffer manager was enabled unexpectedly; "
             "this probe supplies its own buffers");
        session->close();
        engine.shutdown();
        return 7;
    }

    if (static_cast<int32_t>(halStream.overrideFormat) != 35) {
        LOGE("HAL did not preserve YUV_420_888 format");
        session->close();
        engine.shutdown();
        return 8;
    }

    // Obtain the default PREVIEW request settings.
    CameraMetadata settings;
    status = session->constructDefaultRequestSettings(
            aidl::android::hardware::camera::device::RequestTemplate::PREVIEW,
            &settings);

    if (!status.isOk()) {
        LOGE("constructDefaultRequestSettings failed: %s",
             status.getDescription().c_str());
        session->close();
        engine.shutdown();
        return 9;
    }

    std::vector<std::unique_ptr<FrameBuffer>> frameBuffers;
    frameBuffers.reserve(kFrameCount);

    const uint64_t allocationUsage =
            static_cast<uint64_t>(halStream.producerUsage) |
            static_cast<uint64_t>(halStream.consumerUsage) |
            AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;

    // Capture one frame at a time. Each request uses a fresh buffer ID.
    for (int frame = 0; frame < kFrameCount; ++frame) {
        auto frameBuffer = std::make_unique<FrameBuffer>();
        frameBuffer->id = static_cast<uint64_t>(frame + 1);

        AHardwareBuffer_Desc desc{};
        desc.width = kWidth;
        desc.height = kHeight;
        desc.layers = 1;
        desc.format = AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420;
        desc.usage = allocationUsage;
        desc.stride = 0;

        const int allocResult =
                AHardwareBuffer_allocate(&desc, &frameBuffer->buffer);

        if (allocResult != 0 || frameBuffer->buffer == nullptr) {
            LOGE("Frame %d: AHardwareBuffer allocation failed: %d",
                 frame, allocResult);
            break;
        }

        callback->addBuffer(frameBuffer->id, frameBuffer->buffer);

        const native_handle_t* nativeHandle =
                AHardwareBuffer_getNativeHandle(frameBuffer->buffer);

        StreamBuffer outputBuffer{};
        outputBuffer.streamId = kStreamId;
        outputBuffer.bufferId = frameBuffer->id;
        outputBuffer.status = BufferStatus::OK;

        if (!copyNativeHandle(
                    nativeHandle,
                    &outputBuffer.buffer)) {
            LOGE("Frame %d: failed to copy AIDL native handle", frame);
            break;
        }

        // Default-constructed acquireFence represents no fence (-1).
        CaptureRequest request{};
        request.frameNumber = frame;
        request.fmqSettingsSize = 0;
        request.settings = settings;
        request.outputBuffers = {outputBuffer};

        std::vector<CaptureRequest> requests = {request};
        std::vector<BufferCache> caches;
        int32_t processed = 0;

        LOGI("Submitting capture request %d", frame);

        status = session->processCaptureRequest(
                requests, caches, &processed);

        if (!status.isOk() || processed != 1) {
            LOGE("Frame %d: processCaptureRequest failed: %s processed=%d",
                 frame, status.getDescription().c_str(), processed);
            break;
        }

        LOGI("Frame %d: request accepted", frame);
        frameBuffers.push_back(std::move(frameBuffer));

        if (!callback->waitForFrames(frame + 1, 10000)) {
            LOGE("Frame %d: timed out waiting for CaptureResult",
                 frame);
            break;
        }

        if (callback->completedFrames() < frame + 1) {
            LOGE("Frame %d: capture processing failed", frame);
            break;
        }
    }

    LOGI("Capture loop completed: %d/%d frames processed",
         callback->completedFrames(), kFrameCount);

    session->flush();
    session->close();

    // Reset only after all frames have been processed.
    const bool resetOk = engine.reset();
    LOGI("ArcSoft reset: %s", resetOk ? "OK" : "FAILED");

    engine.shutdown();

    LOGI("========== PROBE FINISHED ==========");
    return callback->completedFrames() == kFrameCount ? 0 : 10;
}
