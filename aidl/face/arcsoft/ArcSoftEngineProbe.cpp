
#include "ArcSoftEngine.h"

#include <android/log.h>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#define LOG_TAG "ArcSoftEngineProbe"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

using motorola::face::ArcSoftEngine;
using motorola::face::ArcSoftDetectResult;

namespace {

constexpr int kFrameCount = 5;

bool parseUint32(const char* value, uint32_t* output) {
    if (value == nullptr || output == nullptr || *value == '\0') {
        return false;
    }

    char* end = nullptr;
    const unsigned long parsed = std::strtoul(value, &end, 10);

    if (end == value || *end != '\0' ||
            parsed > std::numeric_limits<uint32_t>::max()) {
        return false;
    }

    *output = static_cast<uint32_t>(parsed);
    return true;
}

bool calculateFrameSize(
        uint32_t width,
        uint32_t height,
        uint32_t stride,
        size_t* totalSize) {
    if (totalSize == nullptr ||
            width == 0 || height == 0 ||
            (width & 1U) != 0 || (height & 1U) != 0 ||
            stride < width) {
        return false;
    }

    constexpr size_t maxSize = std::numeric_limits<size_t>::max();

    if (static_cast<size_t>(height) > maxSize / stride) {
        return false;
    }

    const size_t ySize = static_cast<size_t>(stride) * height;
    const size_t uvRows = height / 2;

    if (uvRows > (maxSize - ySize) / stride) {
        return false;
    }

    *totalSize = ySize + static_cast<size_t>(stride) * uvRows;
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 5) {
        LOGE("Usage: %s <nv21-file> <width> <height> <stride>", argv[0]);
        return 2;
    }

    const std::string filePath = argv[1];

    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;

    if (!parseUint32(argv[2], &width) ||
            !parseUint32(argv[3], &height) ||
            !parseUint32(argv[4], &stride)) {
        LOGE("Invalid width, height or stride");
        return 2;
    }

    size_t expectedSize = 0;

    if (!calculateFrameSize(
                width, height, stride, &expectedSize)) {
        LOGE("Invalid NV21 dimensions or stride");
        return 2;
    }

    std::ifstream input(filePath, std::ios::binary);
    if (!input) {
        LOGE("Cannot open input file: %s", filePath.c_str());
        return 3;
    }

    std::vector<uint8_t> frame;
    frame.resize(expectedSize);

    input.read(
            reinterpret_cast<char*>(frame.data()),
            static_cast<std::streamsize>(frame.size()));

    if (input.gcount() !=
            static_cast<std::streamsize>(expectedSize)) {
        LOGE("Invalid NV21 file size: expected=%zu actual=%lld",
             expectedSize,
             static_cast<long long>(input.gcount()));
        return 3;
    }

    LOGI("Input: %s", filePath.c_str());
    LOGI("Image: %ux%u stride=%u size=%zu",
         width, height, stride, expectedSize);

    ArcSoftEngine engine;

    const std::string faceLibrary =
            "/vendor/lib64/libarcsoft_faceid.so";
    const std::string mpbaseLibrary =
            "/vendor/lib64/libmpbase.so";

    if (!engine.initialize(
                faceLibrary,
                mpbaseLibrary,
                "lineage-face-probe")) {
        LOGE("ArcSoft initialization failed");
        return 4;
    }

    LOGI("ArcSoft initialized successfully");
    LOGI("Starting sequential detection: %d frames", kFrameCount);

    int successfulFrames = 0;

    for (int i = 0; i < kFrameCount; ++i) {
        ArcSoftDetectResult result{};

        const bool detectOk = engine.detectNv21(
                frame.data(),
                frame.size(),
                width,
                height,
                stride,
                &result);

        LOGI("Frame[%d]: detect=%s faceCount=%d",
             i,
             detectOk ? "true" : "false",
             result.faceCount);

        for (size_t j = 0; j < 8; ++j) {
            LOGI("Frame[%d] status[%zu]=%lld",
                 i,
                 j,
                 static_cast<long long>(result.faceStatus[j]));
        }

        if (!detectOk) {
            LOGE("Detection failed at frame %d", i);
            break;
        }

        ++successfulFrames;
    }

    LOGI("Detection summary: %d/%d successful",
         successfulFrames, kFrameCount);

    const bool resetOk = engine.reset();

    LOGI("Reset returned: %s",
         resetOk ? "true" : "false");

    engine.shutdown();

    LOGI("Engine shutdown completed");

    return successfulFrames == kFrameCount && resetOk ? 0 : 5;
}

