/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <hardware/hw_auth_token.h>
#include <stdint.h>

#include <memory>
#include <vector>

namespace aidl::vendor::lineage::biometrics::iris {

/* The sensor and IR LED settings the trustlet's auto exposure works with. */
enum {
    PARAM_EXPOSURE_NS = 0,
    PARAM_GAIN,
    PARAM_PULSE_WIDTH_NS,
    PARAM_PULSE_DELAY_NS,
    PARAM_LED_CURRENT,
    PARAM_COUNT,
};

/* What IrisTlc_InitLib takes: current value and range of each setting. */
struct CameraParams {
    int32_t current[PARAM_COUNT];
    int32_t min[PARAM_COUNT];
    int32_t max[PARAM_COUNT];
};
static_assert(sizeof(CameraParams) == 0x3c);

struct EnrollFrame {
    /* 0: capture accepted; > 0: guidance for the user; < 0: failure */
    int result = 0;
    int templateLen = 0;
    /* how complete the enrollment is after an accepted capture, in percent */
    int progress = 0;
    int status = 0;
    /* settings for the next frame, -1 to keep one */
    int32_t next[PARAM_COUNT] = {-1, -1, -1, -1, -1};
    /* where the trustlet sees the eyes and how large they are; only logged */
    int32_t eyeInfo[14] = {};
};

struct IdentifyFrame {
    /* 0: an enrolled iris; kNoMatch: another one; other values > 0: guidance; < 0: failure */
    int result = 0;
    int32_t next[PARAM_COUNT] = {-1, -1, -1, -1, -1};
    int32_t eyeInfo[14] = {};
};

/*
 * Samsung's client library of the iris trusted application (libIrisTlc). Every call ends up
 * in the secure world; the camera buffers are passed as secure dma-buf file descriptors.
 */
class IrisTrustlet {
  public:
    static constexpr size_t kTemplateSize = 0x80000;
    static constexpr size_t kMetadataSize = 0xa000;
    static constexpr int kNoMatch = 4002;

    static std::unique_ptr<IrisTrustlet> load();

    bool init(CameraParams& params, int width, int height);
    void deinit();

    /* A challenge for the auth token, and the metadata that goes with it. */
    bool preEnroll(uint64_t* challenge, std::vector<uint8_t>* metadata);
    /* Opens the enrollment session; the token is verified in the secure world. */
    bool enroll(const std::vector<uint8_t>& token, std::vector<uint8_t>& metadata,
                const char* storePath);
    /* Lets the trustlet look at one frame. */
    int preview(int fd, int width, int height, int rotation);
    /*
     * The wide band around the eyes of the last preview, for the user to line them up, mirrored
     * like a mirror shows it.
     */
    std::vector<uint8_t> previewImage(int* width, int* height) const;
    EnrollFrame enrollFrame(int fd, int userId, int width, int height, int rotation,
                            std::vector<uint8_t>* templateOut);
    /* The metadata to keep next to the templates. */
    bool encryptMetadata(std::vector<uint8_t>* out);
    uint64_t authenticatorId();

    /*
     * Loads what an enrollment stored, to compare frames with it. {@code token} becomes the
     * request for the auth token of a match.
     */
    bool initAuthenticate(uint64_t operationId, int userId, std::vector<uint8_t>& templateData,
                          std::vector<uint8_t>& secureId, const char* storePath,
                          hw_auth_token_t* token);
    /* {@code templateOut} is empty unless the match has improved the template. */
    IdentifyFrame identifyFrame(int fd, int width, int height, int rotation,
                                std::vector<uint8_t>* templateOut);
    /* Has the secure world sign the token of the match it just found. */
    bool authenticate(hw_auth_token_t* token);

  private:
    IrisTrustlet() = default;

    int (*mInit)(int, int);
    int (*mInitLib)(int, int, void*, int, int);
    int (*mDeinit)(int);
    int (*mPreEnroll)(uint64_t*, void*, int*);
    int (*mEnroll)(const void*, void*, const char*, int);
    int (*mDecryptMetaData)(int, void*, int, void**);
    int (*mEncryptMetaData)(int, void*, void*, int*);
    int (*mGetAuthId)(uint64_t*, int);
    int (*mGetPreviewFrame)(int, int, int, int, int, void*, int);
    int (*mGetPreviewFrameDone)(int, int, int);
    int (*mInitAuthenticate)(const void*, int, int, const void*, int, const char*, int, int);
    int (*mOnIdentifyFrame)(int, int, int, int, void*, int, void*, void*, int*, int*);
    int (*mAuthenticate)(void*, void*, int*);
    int (*mOnEnrollFrame)(int, int, int, int, int, void*, int*, int*, int*, void*, int, void*);

    std::vector<uint8_t> mPreview;
    int mPreviewWidth = 0;
    int mPreviewHeight = 0;
};

}  // namespace aidl::vendor::lineage::biometrics::iris
