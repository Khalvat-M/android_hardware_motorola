/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "face-motorola-camera"

// Front camera frames straight from the camera HAL, without cameraserver.
//
// A vendor process cannot use camera2ndk (cameraserver lives in the framework
// service manager and its AIDL is not VINTF-stable), so this talks to the
// camera provider HAL the way cameraserver itself does:
//
//   ICameraProvider -> ICameraDevice -> ICameraDeviceSession
//
// Deliberate differences from cameraserver:
//  * ICameraProvider::setCallback() is NEVER called. The contract gives it to
//    cameraserver; calling it would steal cameraserver's status callback.
//  * No arbitration with cameraserver or app-ops. If an app holds the front
//    camera, open() fails (CAMERA_IN_USE) and no frames are produced.
//  * Frames are fed unrotated, like the vendor app did.
//
// Not yet run on a device: expect to iterate on this file with real logs.

#include "FrameSource.h"

#include <android-base/logging.h>
#include <android-base/properties.h>

#include <aidl/android/hardware/camera/common/CameraMetadataType.h>
#include <aidl/android/hardware/camera/device/BnCameraDeviceCallback.h>
#include <aidl/android/hardware/camera/device/ICameraDevice.h>
#include <aidl/android/hardware/camera/device/ICameraDeviceSession.h>
#include <aidl/android/hardware/camera/provider/ICameraProvider.h>
#include <aidl/android/hardware/common/fmq/SynchronizedReadWrite.h>
#include <aidlcommonsupport/NativeHandle.h>
#include <android/binder_manager.h>
#include <android/hardware_buffer.h>
#include <fmq/AidlMessageQueue.h>
#include <poll.h>
#include <system/camera_metadata.h>
#include <system/camera_vendor_tags.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace aidl::android::hardware::biometrics::face {

namespace {

namespace cam = aidl::android::hardware::camera;
using cam::common::CameraMetadataType;
using cam::device::BnCameraDeviceCallback;
using cam::device::BufferRequest;
using cam::device::BufferRequestStatus;
using cam::device::BufferStatus;
using cam::device::CameraMetadata;
using cam::device::CaptureRequest;
using cam::device::CaptureResult;
using cam::device::ErrorCode;
using cam::device::HalStream;
using cam::device::ICameraDevice;
using cam::device::ICameraDeviceSession;
using cam::device::NotifyMsg;
using cam::device::RequestTemplate;
using cam::device::Stream;
using cam::device::StreamBuffer;
using cam::device::StreamBufferRet;
using cam::device::StreamConfiguration;
using cam::device::StreamConfigurationMode;
using cam::device::StreamRotation;
using cam::device::StreamType;
using cam::provider::ICameraProvider;
using aidl::android::hardware::common::NativeHandle;
using aidl::android::hardware::common::fmq::MQDescriptor;
using aidl::android::hardware::common::fmq::SynchronizedReadWrite;
using aidl::android::hardware::graphics::common::BufferUsage;
using aidl::android::hardware::graphics::common::Dataspace;
using aidl::android::hardware::graphics::common::PixelFormat;
using ResultMQ = ::android::AidlMessageQueue<int8_t, SynchronizedReadWrite>;

// What the vendor app asked for; camera1-characteristics.bin lists 640x480
// YUV_420_888 as a supported output (16.6 ms min frame duration, no stall).
constexpr int kWidth = 640;
constexpr int kHeight = 480;
constexpr int kMinBuffers = 2;
constexpr int kMaxBuffers = 4;
constexpr int kStreamId = 0;
constexpr int kFenceTimeoutMs = 1000;
constexpr int kInflightDrainMs = 1000;
constexpr int kMaxSubmitFailures = 10;
constexpr int kYuv420888 = 0x23;

// The vendor tag the Motorola camera app sets so the HAL selects its face unlock
// pipeline. Its id is resolved by name from the HAL; the rtwo value
// (dumpsys media.camera) is only a fallback.
constexpr char kFaceTagSection[] = "com.lenovo.moto.clientapp";
constexpr char kFaceTagName[] = "is_mot_faceunlock";
constexpr uint32_t kFaceTagFallback = 0x811a0003;

// --- vendor tag ops (process global; required to write vendor tags) --------------

struct VendorTagState {
    uint32_t tag = kFaceTagFallback;
    int type = TYPE_BYTE;
    std::string section = kFaceTagSection;
    std::string name = kFaceTagName;
};
VendorTagState gVendorTag;

int vtCount(const vendor_tag_ops_t*) { return 1; }
void vtAll(const vendor_tag_ops_t*, uint32_t* out) { out[0] = gVendorTag.tag; }
const char* vtSection(const vendor_tag_ops_t*, uint32_t tag) {
    return tag == gVendorTag.tag ? gVendorTag.section.c_str() : nullptr;
}
const char* vtName(const vendor_tag_ops_t*, uint32_t tag) {
    return tag == gVendorTag.tag ? gVendorTag.name.c_str() : nullptr;
}
int vtType(const vendor_tag_ops_t*, uint32_t tag) {
    return tag == gVendorTag.tag ? gVendorTag.type : -1;
}
vendor_tag_ops_t gVendorOps = {vtCount, vtAll, vtSection, vtName, vtType, {}};

// --- metadata helpers ----------------------------------------------------------

// camera_metadata_t needs alignment; an int8_t vector from the AIDL layer does
// not promise it, so every read goes through an aligned copy.
struct AlignedMetadata {
    std::vector<uint64_t> storage;
    const camera_metadata_t* get() const {
        return reinterpret_cast<const camera_metadata_t*>(storage.data());
    }
};

bool alignMetadata(const CameraMetadata& md, AlignedMetadata* out) {
    const size_t size = md.metadata.size();
    if (size < sizeof(camera_metadata_t)) return false;
    out->storage.assign((size + 7) / 8, 0);
    memcpy(out->storage.data(), md.metadata.data(), size);
    return validate_camera_metadata_structure(out->get(), &size) == OK;
}

bool supportsStream(const AlignedMetadata& ch, int format, int w, int h) {
    camera_metadata_ro_entry_t e;
    if (find_camera_metadata_ro_entry(ch.get(), ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS,
                                      &e) != 0) {
        return false;
    }
    for (size_t i = 0; i + 3 < e.count; i += 4) {
        // {format, width, height, direction}; direction 0 = output
        if (e.data.i32[i] == format && e.data.i32[i + 1] == w && e.data.i32[i + 2] == h &&
            e.data.i32[i + 3] == ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT) {
            return true;
        }
    }
    return false;
}

// Copies `base` (if any) and sets the byte tag `tag` to 1.
bool withFaceUnlockTag(const CameraMetadata* base, uint32_t tag, CameraMetadata* out) {
    AlignedMetadata src;
    const bool haveBase = base != nullptr && alignMetadata(*base, &src);
    const size_t entries = (haveBase ? get_camera_metadata_entry_count(src.get()) : 0) + 1;
    const size_t data = (haveBase ? get_camera_metadata_data_count(src.get()) : 0) + 16;

    camera_metadata_t* dst = allocate_camera_metadata(entries, data);
    if (dst == nullptr) return false;
    if (haveBase && append_camera_metadata(dst, src.get()) != OK) {
        free_camera_metadata(dst);
        return false;
    }

    const uint8_t one = 1;
    camera_metadata_entry_t existing;
    int rc;
    if (find_camera_metadata_entry(dst, tag, &existing) == OK) {
        rc = update_camera_metadata_entry(dst, existing.index, &one, 1, nullptr);
    } else {
        rc = add_camera_metadata_entry(dst, tag, &one, 1);
    }
    if (rc != OK) {
        LOG(ERROR) << "Cannot set the face unlock vendor tag " << std::hex << tag << ": " << rc;
        free_camera_metadata(dst);
        return false;
    }
    const size_t size = get_camera_metadata_size(dst);
    const int8_t* p = reinterpret_cast<const int8_t*>(dst);
    out->metadata.assign(p, p + size);
    free_camera_metadata(dst);
    return true;
}

bool waitFence(const NativeHandle& fence) {
    if (fence.fds.empty()) return true;
    const int fd = fence.fds[0].get();
    if (fd < 0) return true;
    pollfd p{fd, POLLIN, 0};
    int rc;
    do {
        rc = poll(&p, 1, kFenceTimeoutMs);
    } while (rc < 0 && errno == EINTR);
    return rc > 0;  // a signalled sync fence is readable
}

struct Collector {
    std::vector<std::string> instances;
};
void collectInstance(const char* instance, void* ctx) {
    static_cast<Collector*>(ctx)->instances.push_back(instance);
}

}  // namespace

class ProviderFrameSource : public FrameSource {
  public:
    ~ProviderFrameSource() override { stop(); }

    bool start(Callback callback) override;
    void stop() override;

  private:
    class DeviceCallback;
    friend class DeviceCallback;

    struct Slot {
        AHardwareBuffer* buffer = nullptr;
        bool handleSent = false;
    };

    bool connectProvider();
    bool selectCamera();
    void resolveVendorTag();
    bool openAndConfigure();
    bool allocateBuffers(const HalStream& halStream);
    void submitLoop();
    void onResult(const CaptureResult& result);
    void deliver(int slot, const NativeHandle& fence);
    void releaseSlot(int slot);

    Callback mConsumer;
    std::shared_ptr<ICameraProvider> mProvider;
    std::shared_ptr<ICameraDevice> mDevice;
    std::shared_ptr<ICameraDeviceSession> mSession;
    std::shared_ptr<DeviceCallback> mDeviceCallback;
    std::unique_ptr<ResultMQ> mResultQueue;
    CameraMetadata mSettings;

    std::mutex mMutex;
    std::condition_variable mCv;
    std::deque<int> mFree;
    std::vector<Slot> mSlots;
    int mInflight = 0;
    bool mRunning = false;
    bool mStarted = false;
    bool mSettingsSent = false;
    int32_t mFrameNumber = 0;
    std::thread mSubmitter;
};

class ProviderFrameSource::DeviceCallback : public BnCameraDeviceCallback {
  public:
    explicit DeviceCallback(ProviderFrameSource* owner) : mOwner(owner) {}

    // Waits for any callback in flight, so the owner may be destroyed afterwards.
    void detach() {
        std::lock_guard lock(mMutex);
        mOwner = nullptr;
    }

    ndk::ScopedAStatus notify(const std::vector<NotifyMsg>& msgs) override {
        for (const NotifyMsg& m : msgs) {
            if (m.getTag() == NotifyMsg::Tag::error) {
                const auto& e = m.get<NotifyMsg::Tag::error>();
                LOG(ERROR) << "Camera error " << static_cast<int>(e.errorCode) << " frame "
                           << e.frameNumber << " stream " << e.errorStreamId;
            }
        }
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus processCaptureResult(const std::vector<CaptureResult>& results) override {
        std::lock_guard lock(mMutex);
        if (mOwner == nullptr) return ndk::ScopedAStatus::ok();
        for (const CaptureResult& r : results) mOwner->onResult(r);
        return ndk::ScopedAStatus::ok();
    }

    // The HAL buffer manager is not used: every buffer comes with the request.
    ndk::ScopedAStatus requestStreamBuffers(const std::vector<BufferRequest>&,
                                            std::vector<StreamBufferRet>*,
                                            BufferRequestStatus* _aidl_return) override {
        *_aidl_return = BufferRequestStatus::FAILED_UNKNOWN;
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus returnStreamBuffers(const std::vector<StreamBuffer>&) override {
        return ndk::ScopedAStatus::ok();
    }

  private:
    std::mutex mMutex;
    ProviderFrameSource* mOwner;
};

bool ProviderFrameSource::connectProvider() {
    std::string name = ::android::base::GetProperty("vendor.face.motorola.camera_provider", "");
    if (name.empty()) {
        Collector c;
        AServiceManager_forEachDeclaredInstance(ICameraProvider::descriptor, &c, collectInstance);
        for (const std::string& inst : c.instances) {
            // "external/N" serves USB cameras; the built-in camera is the one we want.
            if (inst.rfind("external", 0) == 0) continue;
            const std::string candidate = std::string(ICameraProvider::descriptor) + "/" + inst;
            ndk::SpAIBinder binder(AServiceManager_checkService(candidate.c_str()));
            if (binder.get() == nullptr) continue;
            mProvider = ICameraProvider::fromBinder(binder);
            if (mProvider != nullptr) {
                LOG(INFO) << "Camera provider " << candidate;
                return true;
            }
        }
        LOG(ERROR) << "No camera provider instance is declared and running";
        return false;
    }
    ndk::SpAIBinder binder(AServiceManager_checkService(name.c_str()));
    mProvider = binder.get() != nullptr ? ICameraProvider::fromBinder(binder) : nullptr;
    return mProvider != nullptr;
}

bool ProviderFrameSource::selectCamera() {
    std::vector<std::string> names;
    if (!mProvider->getCameraIdList(&names).isOk() || names.empty()) {
        LOG(ERROR) << "getCameraIdList failed";
        return false;
    }

    // The vendor app picked the first camera whose LENS_FACING is FRONT, not a
    // fixed id; id "1" on rtwo. The property lets a device override the choice.
    const std::string preferred = ::android::base::GetProperty("vendor.face.motorola.camera_id", "1");
    std::string chosenName;
    std::shared_ptr<ICameraDevice> chosen, firstFront;
    std::string firstFrontName;
    for (const std::string& name : names) {
        std::shared_ptr<ICameraDevice> dev;
        if (!mProvider->getCameraDeviceInterface(name, &dev).isOk() || dev == nullptr) {
            LOG(WARNING) << "No device interface for " << name;
            continue;
        }
        CameraMetadata ch;
        AlignedMetadata aligned;
        if (!dev->getCameraCharacteristics(&ch).isOk() || !alignMetadata(ch, &aligned)) {
            LOG(WARNING) << "No usable characteristics for " << name;
            continue;
        }
        camera_metadata_ro_entry_t facing;
        if (find_camera_metadata_ro_entry(aligned.get(), ANDROID_LENS_FACING, &facing) != 0 ||
            facing.count < 1) {
            continue;
        }
        const bool front = facing.data.u8[0] == ANDROID_LENS_FACING_FRONT;
        const bool ok640 = supportsStream(aligned, kYuv420888, kWidth, kHeight);
        LOG(INFO) << "Camera " << name << " front=" << front << " yuv640x480=" << ok640;
        if (!front || !ok640) continue;
        if (firstFront == nullptr) {
            firstFront = dev;
            firstFrontName = name;
        }
        if (name.size() > preferred.size() &&
            name.compare(name.size() - preferred.size() - 1, std::string::npos, "/" + preferred) ==
                    0) {
            chosen = dev;
            chosenName = name;
        }
    }
    if (chosen == nullptr) {
        chosen = firstFront;
        chosenName = firstFrontName;
    }
    if (chosen == nullptr) {
        LOG(ERROR) << "No front camera offers YUV_420_888 " << kWidth << "x" << kHeight;
        return false;
    }
    LOG(INFO) << "Using camera " << chosenName;
    mDevice = chosen;
    return true;
}

void ProviderFrameSource::resolveVendorTag() {
    std::vector<cam::common::VendorTagSection> sections;
    if (mProvider->getVendorTags(&sections).isOk()) {
        for (const auto& s : sections) {
            for (const auto& t : s.tags) {
                if (s.sectionName == kFaceTagSection && t.tagName == kFaceTagName) {
                    gVendorTag.tag = static_cast<uint32_t>(t.tagId);
                    gVendorTag.type = static_cast<int>(t.tagType);
                    LOG(INFO) << "Vendor tag " << kFaceTagSection << "." << kFaceTagName << " = 0x"
                              << std::hex << gVendorTag.tag;
                    set_camera_metadata_vendor_ops(&gVendorOps);
                    return;
                }
            }
        }
    }
    LOG(WARNING) << "Vendor tag not listed by the HAL, using fallback 0x" << std::hex
                 << kFaceTagFallback;
    set_camera_metadata_vendor_ops(&gVendorOps);
}

bool ProviderFrameSource::allocateBuffers(const HalStream& hs) {
    if (static_cast<int>(hs.overrideFormat) != kYuv420888) {
        LOG(ERROR) << "HAL overrides the format to " << static_cast<int>(hs.overrideFormat)
                   << "; only YUV_420_888 is handled";
        return false;
    }
    if (hs.enableHalBufferManager) {
        LOG(ERROR) << "HAL buffer manager requested, not supported";
        return false;
    }
    const int count = std::clamp(hs.maxBuffers, kMinBuffers, kMaxBuffers);
    const uint64_t usage = static_cast<uint64_t>(hs.producerUsage) |
                           static_cast<uint64_t>(hs.consumerUsage) |
                           AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN;
    LOG(INFO) << "Stream: " << count << " buffers, usage 0x" << std::hex << usage;

    mSlots.assign(count, Slot{});
    for (int i = 0; i < count; i++) {
        AHardwareBuffer_Desc desc{};
        desc.width = kWidth;
        desc.height = kHeight;
        desc.layers = 1;
        desc.format = AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420;
        desc.usage = usage;
        if (AHardwareBuffer_allocate(&desc, &mSlots[i].buffer) != 0) {
            LOG(ERROR) << "AHardwareBuffer_allocate failed (usage 0x" << std::hex << usage << ")";
            return false;
        }
        mFree.push_back(i);
    }
    return true;
}

bool ProviderFrameSource::openAndConfigure() {
    resolveVendorTag();

    mDeviceCallback = ndk::SharedRefBase::make<DeviceCallback>(this);
    auto st = mDevice->open(mDeviceCallback, &mSession);
    if (!st.isOk() || mSession == nullptr) {
        LOG(ERROR) << "open() failed: " << st.getDescription();
        return false;
    }

    CameraMetadata sessionParams;
    if (!withFaceUnlockTag(nullptr, gVendorTag.tag, &sessionParams)) return false;

    Stream s;
    s.id = kStreamId;
    s.streamType = StreamType::OUTPUT;
    s.width = kWidth;
    s.height = kHeight;
    s.format = PixelFormat::YCBCR_420_888;
    s.usage = static_cast<BufferUsage>(AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN);
    s.dataSpace = Dataspace::UNKNOWN;
    s.rotation = StreamRotation::ROTATION_0;
    s.physicalCameraId = "";
    s.bufferSize = 0;
    s.groupId = -1;
    s.sensorPixelModesUsed = {cam::metadata::SensorPixelMode::ANDROID_SENSOR_PIXEL_MODE_DEFAULT};
    s.dynamicRangeProfile = cam::metadata::RequestAvailableDynamicRangeProfilesMap::
            ANDROID_REQUEST_AVAILABLE_DYNAMIC_RANGE_PROFILES_MAP_STANDARD;
    s.useCase = cam::metadata::ScalerAvailableStreamUseCases::
            ANDROID_SCALER_AVAILABLE_STREAM_USE_CASES_DEFAULT;
    s.colorSpace = -1;  // unspecified

    StreamConfiguration cfg;
    cfg.streams = {s};
    cfg.operationMode = StreamConfigurationMode::NORMAL_MODE;
    cfg.sessionParams = sessionParams;
    cfg.streamConfigCounter = 1;
    cfg.multiResolutionInputImage = false;

    std::vector<HalStream> halStreams;
    st = mSession->configureStreams(cfg, &halStreams);
    if (!st.isOk() || halStreams.size() != 1) {
        LOG(ERROR) << "configureStreams failed: " << st.getDescription();
        return false;
    }
    if (!allocateBuffers(halStreams[0])) return false;

    // The HAL may deliver result metadata through a FMQ; it has to be drained.
    MQDescriptor<int8_t, SynchronizedReadWrite> desc;
    if (mSession->getCaptureResultMetadataQueue(&desc).isOk()) {
        auto queue = std::make_unique<ResultMQ>(desc, false /* resetPointers */);
        if (queue->isValid()) mResultQueue = std::move(queue);
    }

    CameraMetadata tmpl;
    if (!mDevice->constructDefaultRequestSettings(RequestTemplate::PREVIEW, &tmpl).isOk()) {
        LOG(ERROR) << "constructDefaultRequestSettings failed";
        return false;
    }
    return withFaceUnlockTag(&tmpl, gVendorTag.tag, &mSettings);
}

bool ProviderFrameSource::start(Callback callback) {
    if (mStarted) return false;
    mConsumer = std::move(callback);
    if (!connectProvider() || !selectCamera() || !openAndConfigure()) {
        stop();
        return false;
    }
    {
        std::lock_guard lock(mMutex);
        mRunning = true;
        mStarted = true;
    }
    mSubmitter = std::thread([this] { submitLoop(); });
    return true;
}

void ProviderFrameSource::submitLoop() {
    int failures = 0;
    while (true) {
        int slot;
        {
            std::unique_lock lock(mMutex);
            mCv.wait(lock, [this] { return !mRunning || !mFree.empty(); });
            if (!mRunning) return;
            slot = mFree.front();
            mFree.pop_front();
            mInflight++;
        }

        CaptureRequest req;
        req.frameNumber = mFrameNumber++;
        req.fmqSettingsSize = 0;
        // Settings are sent once; an empty request reuses the previous settings.
        if (!mSettingsSent) req.settings = mSettings;
        req.inputBuffer = {-1, 0, NativeHandle(), BufferStatus::ERROR, NativeHandle(),
                           NativeHandle()};
        StreamBuffer out;
        out.streamId = kStreamId;
        out.bufferId = slot + 1;  // 0 means "no buffer"
        out.status = BufferStatus::OK;
        if (!mSlots[slot].handleSent) {
            out.buffer = ::android::dupToAidl(AHardwareBuffer_getNativeHandle(mSlots[slot].buffer));
        }
        req.outputBuffers = {std::move(out)};

        int32_t processed = 0;
        auto st = mSession->processCaptureRequest({req}, {}, &processed);
        if (!st.isOk() || processed != 1) {
            LOG(ERROR) << "processCaptureRequest failed: " << st.getDescription();
            {
                std::lock_guard lock(mMutex);
                mInflight--;
                mFree.push_back(slot);
                mCv.notify_all();
            }
            if (++failures >= kMaxSubmitFailures) {
                LOG(ERROR) << "Giving up on the camera";
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        failures = 0;
        mSettingsSent = true;
        mSlots[slot].handleSent = true;
    }
}

void ProviderFrameSource::onResult(const CaptureResult& result) {
    if (result.fmqResultSize > 0 && mResultQueue != nullptr) {
        std::vector<int8_t> discard(static_cast<size_t>(result.fmqResultSize));
        mResultQueue->read(discard.data(), discard.size());
    }
    for (const StreamBuffer& sb : result.outputBuffers) {
        if (sb.streamId != kStreamId) continue;
        const int slot = static_cast<int>(sb.bufferId) - 1;
        if (slot < 0 || slot >= static_cast<int>(mSlots.size())) {
            LOG(ERROR) << "Result for unknown buffer " << sb.bufferId;
            continue;
        }
        bool running;
        {
            std::lock_guard lock(mMutex);
            running = mRunning;
        }
        if (running && sb.status == BufferStatus::OK) deliver(slot, sb.releaseFence);
        releaseSlot(slot);
    }
}

void ProviderFrameSource::deliver(int slot, const NativeHandle& fence) {
    if (!waitFence(fence)) {
        LOG(WARNING) << "Buffer fence did not signal";
        return;
    }
    AHardwareBuffer* buffer = mSlots[slot].buffer;
    AHardwareBuffer_Planes planes{};
    if (AHardwareBuffer_lockPlanes(buffer, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, nullptr,
                                   &planes) != 0) {
        LOG(ERROR) << "lockPlanes failed";
        return;
    }
    motoface::Nv21Frame frame;
    bool ok = false;
    if (planes.planeCount >= 3) {
        auto make = [&](int i, int rows, int cols) {
            motoface::YuvPlane p;
            p.data = static_cast<const uint8_t*>(planes.planes[i].data);
            p.rowStride = static_cast<int>(planes.planes[i].rowStride);
            p.pixelStride = static_cast<int>(planes.planes[i].pixelStride);
            p.size = static_cast<size_t>(rows - 1) * p.rowStride +
                     static_cast<size_t>(cols - 1) * p.pixelStride + 1;
            return p;
        };
        ok = motoface::yuv420ToNv21(make(0, kHeight, kWidth), make(1, kHeight / 2, kWidth / 2),
                                    make(2, kHeight / 2, kWidth / 2), kWidth, kHeight, &frame);
    } else {
        LOG(ERROR) << "Unexpected plane count " << planes.planeCount;
    }
    AHardwareBuffer_unlock(buffer, nullptr);
    if (!ok) return;
    frame.timestampNs = std::chrono::steady_clock::now().time_since_epoch().count();
    mConsumer(std::move(frame));
}

void ProviderFrameSource::releaseSlot(int slot) {
    std::lock_guard lock(mMutex);
    mFree.push_back(slot);
    if (mInflight > 0) mInflight--;
    mCv.notify_all();
}

void ProviderFrameSource::stop() {
    {
        std::lock_guard lock(mMutex);
        mRunning = false;
        mCv.notify_all();
    }
    if (mSubmitter.joinable()) mSubmitter.join();

    if (mSession != nullptr) {
        mSession->flush();
        {
            std::unique_lock lock(mMutex);
            mCv.wait_for(lock, std::chrono::milliseconds(kInflightDrainMs),
                         [this] { return mInflight == 0; });
        }
        mSession->close();
    }
    if (mDeviceCallback != nullptr) mDeviceCallback->detach();

    mResultQueue.reset();
    mSession.reset();
    mDevice.reset();
    mProvider.reset();
    mDeviceCallback.reset();
    for (Slot& s : mSlots) {
        if (s.buffer != nullptr) AHardwareBuffer_release(s.buffer);
    }
    mSlots.clear();
    mFree.clear();
    mInflight = 0;
    mStarted = false;
    mSettingsSent = false;
}

std::unique_ptr<FrameSource> createProviderFrameSource() {
    return std::make_unique<ProviderFrameSource>();
}

}  // namespace aidl::android::hardware::biometrics::face
