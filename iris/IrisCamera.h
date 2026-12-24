/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <hardware/camera3.h>
#include <hardware/camera_common.h>
#include <system/camera_metadata.h>
#include <system/camera_vendor_tags.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

#include "IrisTrustlet.h"

namespace aidl::vendor::lineage::biometrics::iris {

struct BufferHandle;

/*
 * The iris camera, driven through the vendor camera HAL. It is a hidden camera that only
 * fills secure buffers, so its frames can be read by the trustlet and by nobody else.
 */
class IrisCamera : private camera3_callback_ops_t {
  public:
    static constexpr int kWidth = 2400;
    static constexpr int kHeight = 2400;
    /*
     * The trustlet reads the frames through the cache but the camera writes to memory. Going
     * round several buffers, as the stock service does, pushes the old lines of a buffer out of
     * the cache before it is used again; with a single one the fast cores show parts of the
     * frame before.
     */
    static constexpr int kNumBuffers = 3;

    IrisCamera();
    ~IrisCamera();

    /*
     * True while a picture camera is on or about to open. The iris shares hardware with
     * those, so it must not be opened, and a running scan has to end.
     */
    static bool blocked();

    /* Loads the camera HAL once. */
    bool load();
    /* Opens the sensor and reads its default settings into {@code params}. */
    bool open(CameraParams* params);
    void close();
    /* Captures one frame with {@code params}; returns the dma-buf that holds it, or -1. */
    int capture(const CameraParams& params);
    /* How long the infrared LED stays on after the first capture, known once opened. */
    std::chrono::milliseconds irOnTime() const;

  private:
    static void onResult(const camera3_callback_ops_t* ops, const camera3_capture_result_t* result);
    static void onNotify(const camera3_callback_ops_t* ops, const camera3_notify_msg_t* msg);

    bool findVendorTags();
    bool readParams(CameraParams* params);
    bool allocateBuffers(uint64_t usage, int format);
    const camera_metadata_t* settingsFor(const CameraParams& params);

    camera_module_t* mModule = nullptr;
    vendor_tag_ops_t mVendorTags = {};
    const camera_metadata_t* mCharacteristics = nullptr;

    struct {
        uint32_t shootingMode, gain, gainRange, current, currentRange, maxTime, pulseDelay,
                pulseDelayRange, pulseWidth, pulseWidthRange;
    } mTags = {};

    camera3_device_t* mDevice = nullptr;
    camera3_stream_t mStream = {};
    const camera_metadata_t* mTemplate = nullptr;
    camera_metadata_t* mSettings = nullptr;
    std::array<std::unique_ptr<BufferHandle>, kNumBuffers> mBuffers;
    uint32_t mFrameNumber = 0;

    std::mutex mLock;
    std::condition_variable mDone;
    bool mPending = false;
    bool mBufferOk = false;
    bool mDeviceError = false;
};

}  // namespace aidl::vendor::lineage::biometrics::iris
