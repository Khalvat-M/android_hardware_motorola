/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

namespace motoface::arc {

// The ArcSoft FaceID SDK ships without headers. Every layout and calling
// convention below was recovered from the vendor JNI bridge
// (libarcsoft-lib.so, saveFeature/compare/arcInit) and cross-checked against
// the SDK's own entry points; see the audit report for the evidence.

constexpr int32_t kPixelFormatNv21 = 0x802;  // ASVL_PAF_NV21

// 64 bytes, same layout as ArcSoft's public ASVLOFFSCREEN.
struct ArcImage {
    int32_t type;      // kPixelFormatNv21
    int32_t width;
    int32_t height;
    int32_t reserved0;
    uint8_t* y;        // plane 0
    uint8_t* uv;       // plane 1, y + width * height for contiguous NV21
    int32_t reserved1[4];
    int32_t y_stride;  // pitch of plane 0
    int32_t uv_stride; // pitch of plane 1
    int32_t reserved2[2];
};
static_assert(sizeof(ArcImage) == 64);

// 72 bytes. face_count (offset 64) is the field the vendor bridge tests.
struct ArcDetectResult {
    int64_t face_status[8];
    int32_t face_count;
    int32_t reserved;
};
static_assert(sizeof(ArcDetectResult) == 72);

// Output of ARC_FI_ExtractFeaturesForRegister: 88 bytes. The data pointers are
// owned by the SDK and are only valid until the next SDK call on the handle.
struct ArcFeature {
    uint8_t* data;
    int32_t size;
    int32_t reserved;
};
struct ArcFeatureSet {
    ArcFeature items[5];
    int32_t count;
    int32_t reserved;
};
static_assert(sizeof(ArcFeature) == 16);
static_assert(sizeof(ArcFeatureSet) == 88);

// Input element of ARC_FI_SetRegisterData: 24 bytes, built by the vendor
// bridge as {data, size, 0, 1}.
struct ArcRegisterRecord {
    const uint8_t* data;
    int32_t size;
    int32_t zero;
    int32_t one;
    int32_t reserved;
};
static_assert(sizeof(ArcRegisterRecord) == 24);

// Output of ARC_FI_Recognize: 24 bytes. The bridge reads the int32 at offset 20
// but only to decide whether to log a failure; the verdict is the return code.
struct ArcRecognizeResult {
    uint8_t raw[24];
    int32_t flag() const {
        int32_t v;
        std::memcpy(&v, raw + 20, sizeof(v));
        return v;
    }
};
static_assert(sizeof(ArcRecognizeResult) == 24);

// Status codes. Only the ones the bridge or the SDK entry points use
// verbatim are named; anything else is reported numerically.
constexpr int kOk = 0;
constexpr int kInvalidHandleOrParam = 2;  // SetRegisterData(NULL ctx)
constexpr int kMerrBase = 0x7000;
constexpr int kNoMatch = 0x700d;           // negative verdict / "need more"
constexpr int kRegisterFailed = 0x7010;    // SetRegisterData add failure

std::string statusText(int status);

// Thin, mockable view of the SDK entry points.
class ArcSdkApi {
  public:
    virtual ~ArcSdkApi() = default;

    virtual std::string version() = 0;
    virtual int init(void** ctx, int mode) = 0;
    virtual int uninit(void** ctx) = 0;
    virtual int reset(void* ctx) = 0;
    virtual int setProcessDataType(void* ctx, int type) = 0;
    virtual int setDeviceUniqueTag(void* ctx, const char* tag, int len) = 0;
    virtual int detectFace(void* ctx, const ArcImage* image, ArcDetectResult* out) = 0;
    virtual int extractFeaturesForRegister(void* ctx, const ArcImage* image,
                                           const ArcDetectResult* detect,
                                           ArcFeatureSet* out) = 0;
    // records == nullptr clears the SDK's template database; otherwise the
    // records are appended to it.
    virtual int setRegisterData(void* ctx, const ArcRegisterRecord* records, int count) = 0;
    virtual int recognize(void* ctx, const ArcImage* image, const ArcDetectResult* detect,
                          ArcRecognizeResult* out) = 0;
};

// dlopen()s libmpbase.so + libarcsoft_faceid.so. Returns nullptr (and fills
// *error) when the SDK is not installed or its surface is incomplete.
std::unique_ptr<ArcSdkApi> loadSdk(std::string* error);

}  // namespace motoface::arc
