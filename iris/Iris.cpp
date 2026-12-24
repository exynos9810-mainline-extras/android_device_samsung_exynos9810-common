/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "IrisHal"

#include "Iris.h"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <hardware/hw_auth_token.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <numeric>
#include <string>

namespace aidl::vendor::lineage::biometrics::iris {

namespace {

constexpr char kStoreRoot[] = "/data/vendor/biometrics/iris";
/* The stock names: one template, covering both eyes, and the secure ids that go with it. */
constexpr char kTemplateFile[] = "0tmpl.dat";
constexpr char kSecureIdFile[] = "sid.dat";
constexpr int kIrisId = 1;
/*
 * How the phone is turned, which is what the trustlet's rotation argument means: it knows how the
 * sensor is mounted. Enrollment is only done holding the phone upright.
 */
constexpr int kRotationPortrait = 0;
/* The kernel's control of the core that runs the secure world, where the trustlet is. */
constexpr char kSecureOsMigrate[] = "/sys/devices/system/sec_os_ctrl/migrate_os";
constexpr char kSecureOsCore[] = "/sys/devices/system/sec_os_ctrl/current_core";
constexpr auto kGuidanceRepeat = std::chrono::seconds(1);

/* IrisManager.IRIS_ERROR_* */
constexpr int kErrorHwUnavailable = 1;
constexpr int kErrorUnableToProcess = 2;
constexpr int kErrorTimeout = 3;
constexpr int kErrorNoSpace = 4;
constexpr int kErrorCanceled = 5;
constexpr int kErrorUnableToRemove = 6;
constexpr int kErrorNoIrises = 11;

/* The stock service calls it another person after this many frames without a match. */
constexpr int kNoMatchFrames = 20;

/* The results of an enroll frame that ask for something other than another frame. */
constexpr int kResultFrameAdded = 25;

// The trustlet does not tell how far an enrollment is before it is complete. It mostly takes 13 to
// 18 good frames, so the progress is counted in these, and waits below 100 % for the trustlet.
constexpr int kExpectedFrames = 18;
constexpr int kMaxEstimatedPercent = 95;

/* Maps the trustlet's results (Samsung's iris library) to IrisManager.IRIS_ACQUIRED_*. */
int acquiredInfo(int code) {
    switch (code) {
        case 2:   // template created
        case 24:  // intermediate result
        case kResultFrameAdded:
            return 0;
        case 3:   // eye not found
        case 19:  // eye not recognized
        case 28:  // not looking at the camera
            return 1;
        case 9:   // over-illuminated, which the light does to eyes that are too near
        case 13:  // move farther
        case 16:  // iris too large
            return 2;
        case 12:  // move closer
        case 14:  // low contrast between iris and sclera
        case 29:  // move closer
            return 3;
        case 4:  // move right, down, left, up
        case 5:
        case 6:
        case 7:
            return 6;
        case 15:  // open the eyes wider
        case 17:  // eyelids not detected
            return 7;
        default:
            return 8;  // nothing the user can act on: a poor frame
    }
}

void moveSecureOs(const char* cluster) {
    if (!::android::base::WriteStringToFile(cluster, kSecureOsMigrate)) {
        PLOG(WARNING) << "cannot move the secure world to " << cluster;
    }
}

/*
 * Runs the secure world on a big core while it exists. Examining a frame with eyes in it takes
 * about half a second on a little one, and the infrared light only stays on for ten.
 */
class SecureOsBoost {
  public:
    SecureOsBoost() { moveSecureOs("b"); }
    ~SecureOsBoost() { moveSecureOs("L"); }
};

std::string userDir(int userId) {
    return std::string(kStoreRoot) + "/" + std::to_string(userId);
}

bool writeFile(const std::string& path, const std::vector<uint8_t>& data) {
    const std::string tmp = path + ".tmp";
    if (!::android::base::WriteStringToFile(std::string(data.begin(), data.end()), tmp) ||
        rename(tmp.c_str(), path.c_str()) != 0) {
        PLOG(ERROR) << "cannot write " << path;
        unlink(tmp.c_str());
        return false;
    }
    return true;
}

bool readFile(const std::string& path, std::vector<uint8_t>* data) {
    std::string content;
    if (!::android::base::ReadFileToString(path, &content)) return false;
    data->assign(content.begin(), content.end());
    return true;
}

void applyNext(CameraParams* params, const int32_t (&next)[PARAM_COUNT]) {
    for (int i = 0; i < PARAM_COUNT; i++) {
        if (next[i] >= 0 && next[i] >= params->min[i] && next[i] <= params->max[i]) {
            params->current[i] = next[i];
        }
    }
}

}  // namespace

Iris::Iris() : mTrustlet(IrisTrustlet::load()) {
    // A service that died while it captured has left the secure world on the big core.
    std::string core;
    if (::android::base::ReadFileToString(kSecureOsCore, &core) &&
        core.find("[b") != std::string::npos) {
        moveSecureOs("L");
    }
}

ndk::ScopedAStatus Iris::isReady(bool* _aidl_return) {
    std::lock_guard<std::mutex> lock(mLock);
    // While an operation runs the worker owns the camera, which is then loaded.
    *_aidl_return = mTrustlet != nullptr && (mBusy || mCamera.load());
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Iris::preEnroll(int64_t* _aidl_return) {
    std::lock_guard<std::mutex> lock(mLock);
    stopWorker();
    uint64_t challenge = 0;
    if (mTrustlet == nullptr || !mTrustlet->preEnroll(&challenge, &mEnrollMetadata)) challenge = 0;
    *_aidl_return = static_cast<int64_t>(challenge);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Iris::postEnroll() {
    std::lock_guard<std::mutex> lock(mLock);
    stopWorker();
    mEnrollMetadata.clear();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Iris::enroll(const std::vector<uint8_t>& hardwareAuthToken, int32_t userId,
                                const std::shared_ptr<IIrisCallback>& callback) {
    std::lock_guard<std::mutex> lock(mLock);
    stopWorker();
    if (callback == nullptr) return ndk::ScopedAStatus::fromExceptionCode(EX_NULL_POINTER);
    if (mTrustlet == nullptr) {
        callback->onError(kErrorHwUnavailable, 0);
        return ndk::ScopedAStatus::ok();
    }
    if (userId < 0 || hardwareAuthToken.size() != sizeof(hw_auth_token_t) ||
        mEnrollMetadata.empty()) {
        LOG(ERROR) << "enroll without an auth token for a preEnroll() challenge";
        callback->onError(kErrorUnableToProcess, 0);
        return ndk::ScopedAStatus::ok();
    }
    mCancel = false;
    mSuperseded = false;
    mBusy = true;
    mWorker = std::thread(&Iris::runEnroll, this, hardwareAuthToken, mEnrollMetadata, userId,
                          callback);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Iris::authenticate(int64_t operationId, int32_t userId,
                                      const std::shared_ptr<IIrisCallback>& callback) {
    std::lock_guard<std::mutex> lock(mLock);
    stopWorker();
    if (callback == nullptr) return ndk::ScopedAStatus::fromExceptionCode(EX_NULL_POINTER);
    if (mTrustlet == nullptr) {
        callback->onError(kErrorHwUnavailable, 0);
        return ndk::ScopedAStatus::ok();
    }
    if (userId < 0) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    mCancel = false;
    mSuperseded = false;
    mBusy = true;
    mWorker = std::thread(&Iris::runAuthenticate, this, operationId, userId, callback);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Iris::cancel() {
    mCancel = true;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Iris::enumerate(int32_t userId, std::vector<int32_t>* _aidl_return) {
    _aidl_return->clear();
    if (userId >= 0 && access((userDir(userId) + "/" + kTemplateFile).c_str(), F_OK) == 0) {
        _aidl_return->push_back(kIrisId);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Iris::remove(int32_t userId, int32_t irisId,
                                const std::shared_ptr<IIrisCallback>& callback) {
    std::lock_guard<std::mutex> lock(mLock);
    stopWorker();
    if (callback == nullptr) return ndk::ScopedAStatus::fromExceptionCode(EX_NULL_POINTER);
    const std::string dir = userDir(userId);
    if (userId < 0 || irisId != kIrisId || unlink((dir + "/" + kTemplateFile).c_str()) != 0) {
        callback->onError(kErrorUnableToRemove, 0);
        return ndk::ScopedAStatus::ok();
    }
    unlink((dir + "/" + kSecureIdFile).c_str());
    rmdir(dir.c_str());
    callback->onRemoved(irisId, 0);
    return ndk::ScopedAStatus::ok();
}

void Iris::stopWorker() {
    if (mWorker.joinable()) {
        mSuperseded = true;
        mCancel = true;
        mWorker.join();
    }
}

void Iris::runEnroll(std::vector<uint8_t> token, std::vector<uint8_t> metadata, int userId,
                     std::shared_ptr<IIrisCallback> callback) {
    const std::string dir = userDir(userId);
    CameraParams params = {};
    int error = kErrorHwUnavailable;
    const SecureOsBoost boost;

    if (mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
        PLOG(ERROR) << "cannot create " << dir;
        error = kErrorNoSpace;
    } else if (mCamera.open(&params)) {
        if (mTrustlet->init(params, IrisCamera::kWidth, IrisCamera::kHeight)) {
            if (mTrustlet->enroll(token, metadata, dir.c_str())) {
                LOG(INFO) << "enrollment started for user " << userId;
                error = captureTemplate(params, userId, dir, callback);
            } else {
                error = kErrorUnableToProcess;
            }
            mTrustlet->deinit();
        }
        mCamera.close();
    }

    mBusy = false;
    if (error != 0 && !mSuperseded) {
        LOG(INFO) << "enrollment ended with error " << error;
        callback->onError(error, 0);
    }
}

int Iris::captureTemplate(CameraParams params, int userId, const std::string& dir,
                          const std::shared_ptr<IIrisCallback>& callback) {
    // The LED chip switches the infrared light off after this long, to protect the eyes. There is
    // nothing left to see then, so the attempt ends and the user starts a new one.
    const auto deadline = std::chrono::steady_clock::now() + mCamera.irOnTime();
    auto lastGuidanceTime = std::chrono::steady_clock::time_point();
    int lastGuidance = 0;
    int failedCaptures = 0;
    int framesAdded = 0;
    std::vector<uint8_t> templateData, bestTemplate;

    while (!mCancel) {
        const auto now = std::chrono::steady_clock::now();
        if (now > deadline) return kErrorTimeout;
        if (IrisCamera::blocked()) return kErrorHwUnavailable;

        const int fd = mCamera.capture(params);
        if (fd < 0) {
            if (++failedCaptures >= 5) return kErrorHwUnavailable;
            continue;
        }
        failedCaptures = 0;

        if (mTrustlet->preview(fd, IrisCamera::kWidth, IrisCamera::kHeight,
                               kRotationPortrait) != 0) {
            return kErrorUnableToProcess;
        }
        int width = 0;
        int height = 0;
        const std::vector<uint8_t> image = mTrustlet->previewImage(&width, &height);
        callback->onPreview(image, width, height);

        // The brightness tells whether the infrared light reaches the user.
        const int light = image.empty() ? 0
                : std::accumulate(image.begin(), image.end(), 0) / static_cast<int>(image.size());
        const CameraParams used = params;

        const EnrollFrame frame =
                mTrustlet->enrollFrame(fd, userId, IrisCamera::kWidth, IrisCamera::kHeight,
                                       kRotationPortrait, &templateData);
        applyNext(&params, frame.next);

        std::string eyes;
        for (const int32_t value : frame.eyeInfo) eyes += " " + std::to_string(value);
        LOG(INFO) << "frame: result " << frame.result << ", light " << light << ", exposure "
                  << used.current[PARAM_EXPOSURE_NS] / 1000 << " us, gain "
                  << used.current[PARAM_GAIN] << ", pulse "
                  << used.current[PARAM_PULSE_WIDTH_NS] / 1000 << " us, led current "
                  << used.current[PARAM_LED_CURRENT] << ", eyes" << eyes;

        if (frame.result < 0) {
            LOG(ERROR) << "enroll frame: " << frame.result;
            return kErrorUnableToProcess;
        }
        if (frame.result == kResultFrameAdded) framesAdded++;
        const int estimate =
                std::min(framesAdded * 100 / kExpectedFrames, kMaxEstimatedPercent);
        if (frame.result > 0) {
            if (frame.result != lastGuidance || now - lastGuidanceTime > kGuidanceRepeat) {
                callback->onAcquired(acquiredInfo(frame.result), frame.result);
                lastGuidance = frame.result;
                lastGuidanceTime = now;
            }
            if (frame.result == kResultFrameAdded) {
                callback->onEnrollProgress(kIrisId, 100 - estimate);
            }
            continue;
        }

        LOG(INFO) << "capture accepted, progress " << frame.progress << " percent, status "
                  << frame.status << ", template " << frame.templateLen << " bytes";
        if (frame.templateLen > 0) bestTemplate = templateData;
        if (frame.progress < 100) {
            callback->onEnrollProgress(kIrisId, 100 - std::max(frame.progress, estimate));
            continue;
        }

        // Complete: keep the template and the secure ids that belong to it.
        std::vector<uint8_t> secureId;
        if (bestTemplate.empty() || !mTrustlet->encryptMetadata(&secureId)) {
            return kErrorUnableToProcess;
        }
        if (!writeFile(dir + "/" + kSecureIdFile, secureId) ||
            !writeFile(dir + "/" + kTemplateFile, bestTemplate)) {
            return kErrorNoSpace;
        }
        if (mTrustlet->authenticatorId() == 0) LOG(WARNING) << "no authenticator id";
        LOG(INFO) << "enrollment complete for user " << userId;
        callback->onEnrollProgress(kIrisId, 0);
        return 0;
    }
    return kErrorCanceled;
}

void Iris::runAuthenticate(int64_t operationId, int userId,
                           std::shared_ptr<IIrisCallback> callback) {
    const std::string dir = userDir(userId);
    CameraParams params = {};
    hw_auth_token_t token = {};
    std::vector<uint8_t> templateData, secureId;
    int error = kErrorHwUnavailable;

    // Nothing is switched on for a user without an iris.
    if (!readFile(dir + "/" + kTemplateFile, &templateData) ||
        !readFile(dir + "/" + kSecureIdFile, &secureId)) {
        error = kErrorNoIrises;
    } else {
        const SecureOsBoost boost;
        if (mCamera.open(&params)) {
            if (mTrustlet->init(params, IrisCamera::kWidth, IrisCamera::kHeight)) {
                if (mTrustlet->initAuthenticate(operationId, userId, templateData, secureId,
                                                dir.c_str(), &token)) {
                    LOG(INFO) << "authentication started for user " << userId;
                    error = matchIris(params, dir, token, callback);
                } else {
                    error = kErrorUnableToProcess;
                }
                mTrustlet->deinit();
            }
            mCamera.close();
        }
    }

    mBusy = false;
    if (error != 0 && !mSuperseded) {
        if (error != kErrorNoIrises) LOG(INFO) << "authentication ended with error " << error;
        callback->onError(error, 0);
    }
}

int Iris::matchIris(CameraParams params, const std::string& dir, hw_auth_token_t token,
                    const std::shared_ptr<IIrisCallback>& callback) {
    // As for an enrollment, there is nothing to see once the infrared light is off.
    const auto deadline = std::chrono::steady_clock::now() + mCamera.irOnTime();
    auto lastGuidanceTime = std::chrono::steady_clock::time_point();
    int lastGuidance = 0;
    int failedCaptures = 0;
    int noMatch = 0;
    std::vector<uint8_t> templateData;

    while (!mCancel) {
        const auto now = std::chrono::steady_clock::now();
        if (now > deadline) return kErrorTimeout;
        if (IrisCamera::blocked()) return kErrorHwUnavailable;

        const int fd = mCamera.capture(params);
        if (fd < 0) {
            if (++failedCaptures >= 5) return kErrorHwUnavailable;
            continue;
        }
        failedCaptures = 0;

        // The trustlet looks at a frame through its preview first; the picture stays here.
        if (mTrustlet->preview(fd, IrisCamera::kWidth, IrisCamera::kHeight,
                               kRotationPortrait) != 0) {
            return kErrorUnableToProcess;
        }
        const IdentifyFrame frame = mTrustlet->identifyFrame(
                fd, IrisCamera::kWidth, IrisCamera::kHeight, kRotationPortrait, &templateData);
        applyNext(&params, frame.next);
        LOG(INFO) << "match: result " << frame.result << ", eyes " << frame.eyeInfo[0]
                  << ", spacing " << std::abs(frame.eyeInfo[1] - frame.eyeInfo[2]);

        if (frame.result < 0) {
            LOG(ERROR) << "identify frame: " << frame.result;
            return kErrorUnableToProcess;
        }
        if (frame.result == IrisTrustlet::kNoMatch) {
            if (++noMatch >= kNoMatchFrames) {
                noMatch = 0;
                callback->onAuthenticated(0, {});
            }
            continue;
        }
        if (frame.result > 0) {
            if (frame.result != lastGuidance || now - lastGuidanceTime > kGuidanceRepeat) {
                callback->onAcquired(acquiredInfo(frame.result), frame.result);
                lastGuidance = frame.result;
                lastGuidanceTime = now;
            }
            continue;
        }

        // The secure world only signs a token for a match of its own: without it this is none.
        if (mCancel) break;
        if (!mTrustlet->authenticate(&token)) return kErrorUnableToProcess;
        if (!templateData.empty()) writeFile(dir + "/" + kTemplateFile, templateData);
        LOG(INFO) << "iris matched";
        const uint8_t* raw = reinterpret_cast<const uint8_t*>(&token);
        callback->onAuthenticated(kIrisId, std::vector<uint8_t>(raw, raw + sizeof(token)));
        return 0;
    }
    return kErrorCanceled;
}

}  // namespace aidl::vendor::lineage::biometrics::iris
