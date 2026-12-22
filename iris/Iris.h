/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <aidl/vendor/lineage/biometrics/iris/BnIris.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "IrisCamera.h"
#include "IrisTrustlet.h"

namespace aidl::vendor::lineage::biometrics::iris {

class Iris : public BnIris {
  public:
    Iris();

    ndk::ScopedAStatus isReady(bool* _aidl_return) override;
    ndk::ScopedAStatus preEnroll(int64_t* _aidl_return) override;
    ndk::ScopedAStatus postEnroll() override;
    ndk::ScopedAStatus enroll(const std::vector<uint8_t>& hardwareAuthToken, int32_t userId,
                              const std::shared_ptr<IIrisCallback>& callback) override;
    ndk::ScopedAStatus authenticate(int64_t operationId, int32_t userId,
                                    const std::shared_ptr<IIrisCallback>& callback) override;
    ndk::ScopedAStatus cancel() override;
    ndk::ScopedAStatus enumerate(int32_t userId, std::vector<int32_t>* _aidl_return) override;
    ndk::ScopedAStatus remove(int32_t userId, int32_t irisId,
                              const std::shared_ptr<IIrisCallback>& callback) override;

  private:
    void runEnroll(std::vector<uint8_t> token, std::vector<uint8_t> metadata, int userId,
                   std::shared_ptr<IIrisCallback> callback);
    /* The capture loop; returns 0 or the IrisManager error that ended it. */
    int captureTemplate(CameraParams params, int userId, const std::string& dir,
                        const std::shared_ptr<IIrisCallback>& callback);
    void runAuthenticate(int64_t operationId, int userId, std::shared_ptr<IIrisCallback> callback);
    /* Compares frames with the enrolled iris; returns 0 or the IrisManager error that ended it. */
    int matchIris(CameraParams params, const std::string& dir, hw_auth_token_t token,
                  const std::shared_ptr<IIrisCallback>& callback);
    /* Cancels and joins the worker without telling its client. */
    void stopWorker();

    IrisCamera mCamera;
    std::unique_ptr<IrisTrustlet> mTrustlet;

    std::mutex mLock;  // serializes the binder calls
    std::thread mWorker;
    std::atomic<bool> mBusy{false};
    std::atomic<bool> mCancel{false};
    /* The worker is being replaced: its client must not hear of it any more. */
    std::atomic<bool> mSuperseded{false};
    std::vector<uint8_t> mEnrollMetadata;
};

}  // namespace aidl::vendor::lineage::biometrics::iris
