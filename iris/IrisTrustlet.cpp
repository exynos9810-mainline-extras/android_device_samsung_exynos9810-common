/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "IrisHal"

#include "IrisTrustlet.h"

#include <android-base/logging.h>
#include <dlfcn.h>

#include <algorithm>

namespace aidl::vendor::lineage::biometrics::iris {

namespace {

static_assert(sizeof(EnrollFrame::eyeInfo) == 0x38);

constexpr int kBiometricIris = 0;
constexpr size_t kPreEnrollMetadataSize = 1024;
/* The normal-world preview the trustlet produces from a frame. */
constexpr int kPreviewShort = 544;
constexpr int kPreviewLong = 960;
constexpr int kMetadataDecrypt = 2;
constexpr int kMetadataEncrypt = 1;
constexpr int kMetadataSecureId = 1;
/* Compare with every enrolled iris. */
constexpr int kAnyIris = -2;
/* What stock calls an iris in the token. The trustlet does the conversion to network order. */
constexpr uint32_t kAuthenticatorIris = 4;
constexpr size_t kAuthenticateDataSize = 1024;
constexpr size_t kTemplateHeaderSize = 5;

template <typename T>
bool resolve(void* lib, const char* name, T* out) {
    *out = reinterpret_cast<T>(dlsym(lib, name));
    if (*out == nullptr) LOG(ERROR) << "missing " << name;
    return *out != nullptr;
}

}  // namespace

std::unique_ptr<IrisTrustlet> IrisTrustlet::load() {
    // libIrisTlc expects the preview library to be loaded already.
    if (dlopen("libIrisLibrary_preview.so", RTLD_NOW | RTLD_GLOBAL) == nullptr) {
        LOG(ERROR) << dlerror();
        return nullptr;
    }
    void* lib = dlopen("libIrisTlc.so", RTLD_NOW);
    if (lib == nullptr) {
        LOG(ERROR) << dlerror();
        return nullptr;
    }

    std::unique_ptr<IrisTrustlet> t(new IrisTrustlet());
    if (!resolve(lib, "IrisTlc_Init", &t->mInit) ||
        !resolve(lib, "IrisTlc_InitLib", &t->mInitLib) ||
        !resolve(lib, "IrisTlc_Deinit", &t->mDeinit) ||
        !resolve(lib, "IrisTlc_PreEnroll", &t->mPreEnroll) ||
        !resolve(lib, "IrisTlc_Enroll", &t->mEnroll) ||
        !resolve(lib, "IrisTlc_DecryptMetaData", &t->mDecryptMetaData) ||
        !resolve(lib, "IrisTlc_EncryptMetaData", &t->mEncryptMetaData) ||
        !resolve(lib, "IrisTlc_GetAuthId", &t->mGetAuthId) ||
        !resolve(lib, "IrisTlc_GetPreviewFrame", &t->mGetPreviewFrame) ||
        !resolve(lib, "IrisTlc_GetPreviewFrameDone", &t->mGetPreviewFrameDone) ||
        !resolve(lib, "IrisTlc_InitAuthenticate", &t->mInitAuthenticate) ||
        !resolve(lib, "IrisTlc_OnIdentifyFrame", &t->mOnIdentifyFrame) ||
        !resolve(lib, "IrisTlc_Authenticate", &t->mAuthenticate) ||
        !resolve(lib, "IrisTlc_OnEnrollFrame", &t->mOnEnrollFrame)) {
        return nullptr;
    }
    t->mPreview.resize(kPreviewShort * kPreviewLong);
    return t;
}

bool IrisTrustlet::init(CameraParams& params, int width, int height) {
    int ret = mInit(0 /* mode */, kBiometricIris);
    if (ret != 0) {
        LOG(ERROR) << "IrisTlc_Init: " << ret;
        return false;
    }
    ret = mInitLib(kBiometricIris, 0 /* oneEye */, &params, width, height);
    if (ret != 0) {
        LOG(ERROR) << "IrisTlc_InitLib: " << ret;
        deinit();
        return false;
    }
    return true;
}

void IrisTrustlet::deinit() {
    const int ret = mDeinit(kBiometricIris);
    if (ret != 0) LOG(ERROR) << "IrisTlc_Deinit: " << ret;
}

bool IrisTrustlet::preEnroll(uint64_t* challenge, std::vector<uint8_t>* metadata) {
    int len = 0;
    *challenge = 0;
    metadata->assign(kPreEnrollMetadataSize, 0);
    const int ret = mPreEnroll(challenge, metadata->data(), &len);
    if (ret != 0 || *challenge == 0 || len <= 0 || static_cast<size_t>(len) > metadata->size()) {
        LOG(ERROR) << "IrisTlc_PreEnroll: " << ret << ", metadata length " << len;
        metadata->clear();
        return false;
    }
    metadata->resize(len);
    return true;
}

bool IrisTrustlet::enroll(const std::vector<uint8_t>& token, std::vector<uint8_t>& metadata,
                          const char* storePath) {
    void* decrypted = nullptr;  // owned by libIrisTlc
    int ret = mDecryptMetaData(kMetadataDecrypt, metadata.data(), metadata.size(), &decrypted);
    if (ret != 0) {
        LOG(ERROR) << "IrisTlc_DecryptMetaData: " << ret;
        return false;
    }
    ret = mEnroll(token.data(), decrypted, storePath, strlen(storePath));
    if (ret != 0) {
        LOG(ERROR) << "IrisTlc_Enroll: " << ret;
        return false;
    }
    return true;
}

int IrisTrustlet::preview(int fd, int width, int height, int rotation) {
    const bool portrait = rotation == 90 || rotation == 270;
    mPreviewWidth = portrait ? kPreviewShort : kPreviewLong;
    mPreviewHeight = portrait ? kPreviewLong : kPreviewShort;
    const int ret = mGetPreviewFrame(fd, width, height, mPreviewWidth, mPreviewHeight,
                                     mPreview.data(), rotation);
    if (ret != 0) {
        LOG(ERROR) << "IrisTlc_GetPreviewFrame: " << ret;
        return ret;
    }
    const int done = mGetPreviewFrameDone(fd, width, height);
    if (done != 0) LOG(ERROR) << "IrisTlc_GetPreviewFrameDone: " << done;
    return done;
}

std::vector<uint8_t> IrisTrustlet::previewImage(int* width, int* height) const {
    // Half the size, which is enough on screen and fits in a oneway binder transaction. The
    // trustlet's picture is upright already; the eyes belong in a 16:9 band in its middle.
    *width = mPreviewWidth / 2;
    *height = std::min(mPreviewHeight / 2, *width * 9 / 16);
    const int top = (mPreviewHeight - *height * 2) / 2;
    std::vector<uint8_t> image(*width * *height);
    for (int y = 0; y < *height; y++) {
        const uint8_t* row = mPreview.data() + (top + y * 2) * mPreviewWidth;
        const uint8_t* next = row + mPreviewWidth;
        for (int x = 0; x < *width; x++) {
            // Mirrored, as a mirror shows it.
            const int from = mPreviewWidth - 2 - x * 2;
            image[y * *width + x] = (row[from] + row[from + 1] + next[from] + next[from + 1]) / 4;
        }
    }
    return image;
}

EnrollFrame IrisTrustlet::enrollFrame(int fd, int userId, int width, int height, int rotation,
                                      std::vector<uint8_t>* templateOut) {
    EnrollFrame frame;

    templateOut->assign(kTemplateSize, 0);
    frame.result = mOnEnrollFrame(fd, userId, width, height, rotation, templateOut->data(),
                                  &frame.templateLen, &frame.progress, &frame.status, frame.eyeInfo,
                                  0 /* flags */, frame.next);
    if (frame.templateLen < 0 || static_cast<size_t>(frame.templateLen) > templateOut->size()) {
        frame.templateLen = 0;
    }
    templateOut->resize(frame.templateLen);
    return frame;
}

bool IrisTrustlet::encryptMetadata(std::vector<uint8_t>* out) {
    int len = 0;
    out->assign(kMetadataSize, 0);
    const int ret = mEncryptMetaData(kMetadataEncrypt, nullptr, out->data(), &len);
    if (ret != 0 || len <= 0 || static_cast<size_t>(len) > out->size()) {
        LOG(ERROR) << "IrisTlc_EncryptMetaData: " << ret << ", length " << len;
        out->clear();
        return false;
    }
    out->resize(len);
    return true;
}

uint64_t IrisTrustlet::authenticatorId() {
    uint64_t id = 0;
    const int ret = mGetAuthId(&id, 0);
    if (ret != 0) LOG(ERROR) << "IrisTlc_GetAuthId: " << ret;
    return id;
}

bool IrisTrustlet::initAuthenticate(uint64_t operationId, int userId,
                                    std::vector<uint8_t>& templateData,
                                    std::vector<uint8_t>& secureId, const char* storePath,
                                    hw_auth_token_t* token) {
    // libIrisTlc copies both into buffers of a fixed size without looking.
    if (templateData.empty() || templateData.size() > kTemplateSize - kTemplateHeaderSize ||
        secureId.empty() ||
        secureId.size() > kPreEnrollMetadataSize) {
        LOG(ERROR) << "bad enrollment: template " << templateData.size() << " bytes, secure id "
                   << secureId.size() << " bytes";
        return false;
    }
    uint64_t sid = 0;
    int ret = mDecryptMetaData(kMetadataSecureId, secureId.data(), secureId.size(),
                               reinterpret_cast<void**>(&sid));
    if (ret != 0) {
        LOG(ERROR) << "IrisTlc_DecryptMetaData: " << ret;
        return false;
    }
    // The secure world does not take the templates as they are kept: they come behind their
    // number (one, which covers both eyes) and their size in network order.
    const uint32_t size = templateData.size();
    std::vector<uint8_t> templates = {1, static_cast<uint8_t>(size >> 24),
                                      static_cast<uint8_t>(size >> 16),
                                      static_cast<uint8_t>(size >> 8),
                                      static_cast<uint8_t>(size)};
    templates.insert(templates.end(), templateData.begin(), templateData.end());
    ret = mInitAuthenticate(templates.data(), templates.size(), userId, nullptr, 0, storePath,
                            strlen(storePath), kAnyIris);
    if (ret != 0) {
        LOG(ERROR) << "IrisTlc_InitAuthenticate: " << ret;
        return false;
    }
    *token = {};
    token->version = HW_AUTH_TOKEN_VERSION;
    token->challenge = operationId;
    token->user_id = sid;
    token->authenticator_id = authenticatorId();
    token->authenticator_type = kAuthenticatorIris;
    return true;
}

IdentifyFrame IrisTrustlet::identifyFrame(int fd, int width, int height, int rotation,
                                          std::vector<uint8_t>* templateOut) {
    IdentifyFrame frame;
    int len = 0;
    int updated = 0;

    templateOut->assign(kTemplateSize, 0);
    frame.result = mOnIdentifyFrame(fd, width, height, rotation, frame.eyeInfo, 0 /* flags */,
                                    frame.next, templateOut->data(), &len, &updated);
    if (frame.result != 0 || updated == 0 || len < 0 ||
        static_cast<size_t>(len) > templateOut->size()) {
        len = 0;
    }
    templateOut->resize(len);
    return frame;
}

bool IrisTrustlet::authenticate(hw_auth_token_t* token) {
    uint8_t data[kAuthenticateDataSize] = {};
    int len = 0;
    const int ret = mAuthenticate(token, data, &len);
    if (ret != 0) LOG(ERROR) << "IrisTlc_Authenticate: " << ret;
    return ret == 0;
}

}  // namespace aidl::vendor::lineage::biometrics::iris
