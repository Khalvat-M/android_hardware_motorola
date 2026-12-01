
#include <aidl/android/hardware/camera/provider/ICameraProvider.h>
#include <aidl/android/hardware/camera/device/ICameraDevice.h>

#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using aidl::android::hardware::camera::provider::ICameraProvider;
using aidl::android::hardware::camera::device::ICameraDevice;

static constexpr const char* kProviderName =
        "android.hardware.camera.provider.ICameraProvider/vendor_qti/0";

static constexpr const char* kFrontCameraId =
        "device@1.1/vendor_qti/1";

static bool dumpCameraCharacteristics(
        const std::shared_ptr<ICameraDevice>& device,
        const std::string& cameraId) {
    aidl::android::hardware::camera::device::CameraMetadata characteristics;

    auto status = device->getCameraCharacteristics(&characteristics);

    if (!status.isOk()) {
        std::cerr << "  getCameraCharacteristics failed: "
                  << status.getDescription() << "\n";
        return false;
    }

    const size_t metadataSize = characteristics.metadata.size();

    std::cout << "  Characteristics retrieved successfully\n"
              << "  Metadata size: " << metadataSize << " bytes\n";

    if (metadataSize == 0) {
        std::cerr << "  Warning: characteristics metadata is empty\n";
        return false;
    }

    const char* path = "/data/local/tmp/camera1-characteristics.bin";

    FILE* output = fopen(path, "wb");
    if (output == nullptr) {
        std::perror("  fopen characteristics");
        return false;
    }

    const size_t written = fwrite(
            characteristics.metadata.data(),
            1,
            metadataSize,
            output);

    const int closeResult = fclose(output);

    if (written != metadataSize || closeResult != 0) {
        std::cerr << "  Failed to write complete characteristics file\n";
        return false;
    }

    std::cout << "  Characteristics saved to: "
              << path << "\n";

    return true;
}

int main() {
    std::cout << "========== CAMERA PROVIDER PROBE ==========\n";

    AIBinder* rawBinder = AServiceManager_checkService(kProviderName);
    if (rawBinder == nullptr) {
        std::cerr << "Provider service not found: "
                  << kProviderName << "\n";
        return 1;
    }

    ndk::SpAIBinder binder(rawBinder);

    std::shared_ptr<ICameraProvider> provider =
            ICameraProvider::fromBinder(binder);

    if (provider == nullptr) {
        std::cerr << "Failed to create ICameraProvider interface\n";
        return 1;
    }

    int32_t providerVersion = -1;
    auto status = provider->getInterfaceVersion(&providerVersion);

    if (!status.isOk()) {
        std::cerr << "Provider getInterfaceVersion failed: "
                  << status.getDescription() << "\n";
        return 1;
    }

    std::cout << "Provider interface version: "
              << providerVersion << "\n";

    std::vector<std::string> cameraIds;
    status = provider->getCameraIdList(&cameraIds);

    if (!status.isOk()) {
        std::cerr << "getCameraIdList failed: "
                  << status.getDescription() << "\n";
        return 1;
    }

    std::cout << "Camera count: " << cameraIds.size() << "\n";

    bool frontCameraFound = false;
    bool characteristicsSucceeded = false;

    for (const auto& id : cameraIds) {
        std::cout << "\nCamera device: " << id << "\n";

        std::shared_ptr<ICameraDevice> device;
        status = provider->getCameraDeviceInterface(id, &device);

        if (!status.isOk()) {
            std::cerr << "  getCameraDeviceInterface failed: "
                      << status.getDescription() << "\n";
            continue;
        }

        if (device == nullptr) {
            std::cerr << "  Device interface is null\n";
            continue;
        }

        int32_t deviceVersion = -1;
        status = device->getInterfaceVersion(&deviceVersion);

        if (!status.isOk()) {
            std::cerr << "  getInterfaceVersion failed: "
                      << status.getDescription() << "\n";
            continue;
        }

        std::cout << "  Device interface version: "
                  << deviceVersion << "\n";

        if (id == kFrontCameraId) {
            frontCameraFound = true;

            std::cout << "  Selected as front camera\n";

            characteristicsSucceeded =
                    dumpCameraCharacteristics(device, id);
        }
    }

    if (!frontCameraFound) {
        std::cerr << "\nFront camera ID "
                  << kFrontCameraId << " was not found\n";
        return 1;
    }

    if (!characteristicsSucceeded) {
        std::cerr << "\nFront camera characteristics retrieval failed\n";
        return 1;
    }

    std::cout << "\nProvider discovery and characteristics retrieval completed\n";
    return 0;
}

