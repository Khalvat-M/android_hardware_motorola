
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace motorola::face {

struct Yuv420Planes {
    const uint8_t* y = nullptr;
    const uint8_t* cb = nullptr;
    const uint8_t* cr = nullptr;

    size_t yStride = 0;
    size_t chromaStride = 0;
    size_t chromaStep = 0;
};

// Converts YUV_420_888 planes to tightly packed NV21 (Y + VU).
// cb and cr must point to the first sample of their respective planes.
bool yuv420ToNv21(
        const Yuv420Planes& planes,
        uint32_t width,
        uint32_t height,
        std::vector<uint8_t>* output);

}  // namespace motorola::face
