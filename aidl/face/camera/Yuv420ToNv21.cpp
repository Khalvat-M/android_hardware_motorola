
#include "Yuv420ToNv21.h"

#include <limits>

namespace motorola::face {

bool yuv420ToNv21(
        const Yuv420Planes& p,
        uint32_t width,
        uint32_t height,
        std::vector<uint8_t>* output) {
    if (output == nullptr || p.y == nullptr || p.cb == nullptr ||
            p.cr == nullptr || width == 0 || height == 0 ||
            p.chromaStep == 0 || p.yStride < width) {
        return false;
    }

    const size_t chromaWidth = (static_cast<size_t>(width) + 1) / 2;
    const size_t chromaHeight = (static_cast<size_t>(height) + 1) / 2;

    if (p.chromaStride == 0 ||
            (chromaWidth - 1) >
                    (std::numeric_limits<size_t>::max() - 1) / p.chromaStep) {
        return false;
    }

    const size_t lastChromaOffset =
            (chromaWidth - 1) * p.chromaStep;

    if (lastChromaOffset >= p.chromaStride) {
        return false;
    }

    if (height > std::numeric_limits<size_t>::max() / width) {
        return false;
    }

    const size_t ySize = static_cast<size_t>(width) * height;

    if (chromaHeight >
            (std::numeric_limits<size_t>::max() - ySize) /
                    (2 * chromaWidth)) {
        return false;
    }

    const size_t totalSize =
            ySize + 2 * chromaWidth * chromaHeight;

    output->resize(totalSize);

    // Copy Y, removing row padding.
    for (size_t row = 0; row < height; ++row) {
        const uint8_t* src = p.y + row * p.yStride;
        uint8_t* dst = output->data() + row * width;
        for (size_t col = 0; col < width; ++col) {
            dst[col] = src[col];
        }
    }

    // NV21 chroma order is V then U.
    uint8_t* dst = output->data() + ySize;

    for (size_t row = 0; row < chromaHeight; ++row) {
        const uint8_t* cbRow = p.cb + row * p.chromaStride;
        const uint8_t* crRow = p.cr + row * p.chromaStride;

        for (size_t col = 0; col < chromaWidth; ++col) {
            const size_t offset = col * p.chromaStep;
            *dst++ = crRow[offset];
            *dst++ = cbRow[offset];
        }
    }

    return true;
}

}  // namespace motorola::face
