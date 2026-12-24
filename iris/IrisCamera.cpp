/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "IrisHal"

#include "IrisCamera.h"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/unique_fd.h>
#include <cutils/native_handle.h>
#include <fcntl.h>
#include <hardware/gralloc.h>
#include <linux/dma-heap.h>
#include <stddef.h>
#include <string.h>
#include <sync/sync.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <chrono>
#include <string>

namespace aidl::vendor::lineage::biometrics::iris {

namespace {

/* The hidden camera of the iris sensor. */
constexpr int kCameraId = 90;
constexpr char kCameraIdString[] = "90";
// From the camera driver.
constexpr char kBlockedPath[] = "/sys/devices/platform/162f0000.fimc_is/iris_blocked";
/* V4L2_PIX_FMT_Y8I, what the HAL calls the 8 bit luminance format of this sensor. */
constexpr int kFormatY8 = 0x20203859;
constexpr char kSecureHeap[] = "/dev/dma_heap/secure_camera-secure";
/* The stock shooting mode of the iris preview. */
constexpr int32_t kShootingModeIris = 18;
constexpr int kStrideAlign = 64;
constexpr auto kFrameTimeout = std::chrono::seconds(3);

void onDeviceStatus(const camera_module_callbacks_t*, int, int) {}
void onTorchStatus(const camera_module_callbacks_t*, const char*, int) {}
camera_module_callbacks_t sModuleCallbacks = {onDeviceStatus, onTorchStatus};

}  // namespace

/*
 * The buffer handle layout of Samsung's gralloc3 (private_handle_t), which the camera HAL
 * reads. The system allocator cannot produce secure buffers in this layout, so the
 * capture buffers are allocated here.
 */
struct BufferHandle {
    native_handle_t header;
    int fd;           // 0x0c
    int attributeFd;  // 0x10
    int reserved0[3];
    int magic;       // 0x20
    int flags;       // 0x24
    int width;       // 0x28
    int height;      // 0x2c
    int format;      // 0x30
    int reserved1;
    uint64_t producerUsage;  // 0x38
    uint64_t consumerUsage;  // 0x40
    uint64_t internalFormat;  // 0x48
    uint64_t allocFormat;     // 0x50
    uint32_t planeOffset;     // 0x58
    uint32_t byteStride;      // 0x5c
    uint32_t allocWidth;      // 0x60
    uint32_t allocHeight;     // 0x64
    uint32_t otherPlanes[8];
    int size;             // 0x88
    uint32_t stride;      // 0x8c
    uint32_t layerCount;  // 0x90
    uint32_t reserved2[31];
};
static_assert(offsetof(BufferHandle, magic) == 0x20);
static_assert(offsetof(BufferHandle, producerUsage) == 0x38);
static_assert(offsetof(BufferHandle, planeOffset) == 0x58);
static_assert(offsetof(BufferHandle, size) == 0x88);
static_assert(sizeof(BufferHandle) == 0x110);

constexpr int kHandleMagic = 0x3141592;
constexpr int kHandleFlagDmaBuf = 1 << 2;
constexpr int kHandleNumFds = 2;

IrisCamera::IrisCamera() : camera3_callback_ops_t{} {
    process_capture_result = onResult;
    notify = onNotify;
}

IrisCamera::~IrisCamera() {
    close();
}

bool IrisCamera::load() {
    if (mModule != nullptr) return true;

    const hw_module_t* module = nullptr;
    int ret = hw_get_module(CAMERA_HARDWARE_MODULE_ID, &module);
    if (ret != 0) {
        LOG(ERROR) << "no camera HAL: " << ret;
        return false;
    }
    camera_module_t* camera = reinterpret_cast<camera_module_t*>(const_cast<hw_module_t*>(module));
    if (camera->init != nullptr && (ret = camera->init()) != 0) {
        LOG(ERROR) << "camera HAL init: " << ret;
        return false;
    }
    camera->set_callbacks(&sModuleCallbacks);

    // The IR settings are vendor tags, which have to be known before the characteristics are read.
    if (camera->get_vendor_tag_ops == nullptr) return false;
    camera->get_vendor_tag_ops(&mVendorTags);
    set_camera_metadata_vendor_ops(&mVendorTags);

    camera_info info = {};
    camera->get_number_of_cameras();
    ret = camera->get_camera_info(kCameraId, &info);
    if (ret != 0) {
        LOG(ERROR) << "no iris camera: " << ret;
        return false;
    }
    mCharacteristics = info.static_camera_characteristics;
    mModule = camera;
    return findVendorTags();
}

bool IrisCamera::findVendorTags() {
    const int count = mVendorTags.get_tag_count(&mVendorTags);
    if (count <= 0) return false;
    std::vector<uint32_t> tags(count);
    mVendorTags.get_all_tags(&mVendorTags, tags.data());

    const struct {
        const char* name;
        uint32_t* tag;
    } wanted[] = {
            {"samsung.android.control.shootingMode", &mTags.shootingMode},
            {"samsung.android.sensor.gain", &mTags.gain},
            {"samsung.android.sensor.info.gainRange", &mTags.gainRange},
            {"samsung.android.led.current", &mTags.current},
            {"samsung.android.led.currentRange", &mTags.currentRange},
            {"samsung.android.led.maxTime", &mTags.maxTime},
            {"samsung.android.led.pulseDelay", &mTags.pulseDelay},
            {"samsung.android.led.pulseDelayRange", &mTags.pulseDelayRange},
            {"samsung.android.led.pulseWidth", &mTags.pulseWidth},
            {"samsung.android.led.pulseWidthRange", &mTags.pulseWidthRange},
    };
    for (const uint32_t tag : tags) {
        const std::string name = std::string(mVendorTags.get_section_name(&mVendorTags, tag)) +
                                 "." + mVendorTags.get_tag_name(&mVendorTags, tag);
        for (const auto& w : wanted) {
            if (name == w.name) *w.tag = tag;
        }
    }
    for (const auto& w : wanted) {
        if (*w.tag == 0) {
            LOG(ERROR) << "camera HAL has no tag " << w.name;
            return false;
        }
    }
    return true;
}

bool IrisCamera::readParams(CameraParams* params) {
    const struct {
        uint32_t current, range;
        int index;
    } settings[] = {
            {ANDROID_SENSOR_EXPOSURE_TIME, ANDROID_SENSOR_INFO_EXPOSURE_TIME_RANGE,
             PARAM_EXPOSURE_NS},
            {mTags.gain, mTags.gainRange, PARAM_GAIN},
            {mTags.pulseWidth, mTags.pulseWidthRange, PARAM_PULSE_WIDTH_NS},
            {mTags.pulseDelay, mTags.pulseDelayRange, PARAM_PULSE_DELAY_NS},
            {mTags.current, mTags.currentRange, PARAM_LED_CURRENT},
    };
    auto value = [](const camera_metadata_ro_entry_t& e, size_t i) -> int32_t {
        return e.type == TYPE_INT64 ? static_cast<int32_t>(e.data.i64[i]) : e.data.i32[i];
    };

    for (const auto& s : settings) {
        camera_metadata_ro_entry_t current = {}, range = {};
        if (find_camera_metadata_ro_entry(mTemplate, s.current, &current) != 0 ||
            find_camera_metadata_ro_entry(mCharacteristics, s.range, &range) != 0 ||
            current.count < 1 || range.count < 2) {
            LOG(ERROR) << "camera HAL reports no default or range for setting " << s.index;
            return false;
        }
        params->current[s.index] = value(current, 0);
        params->min[s.index] = value(range, 0);
        params->max[s.index] = value(range, 1);
    }
    return true;
}

bool IrisCamera::allocateBuffers(uint64_t usage, int format) {
    const uint32_t stride = (kWidth + kStrideAlign - 1) & ~(kStrideAlign - 1);
    const size_t page = getpagesize();
    const size_t size = (stride * kHeight + page - 1) & ~(page - 1);

    ::android::base::unique_fd heap(::open(kSecureHeap, O_RDONLY | O_CLOEXEC));
    if (heap < 0) {
        PLOG(ERROR) << "cannot open " << kSecureHeap;
        return false;
    }
    for (auto& buffer : mBuffers) {
        dma_heap_allocation_data data = {};
        data.len = size;
        data.fd_flags = O_RDWR | O_CLOEXEC;
        if (ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &data) != 0) {
            PLOG(ERROR) << "cannot allocate " << size << " bytes of secure memory";
            return false;
        }

        buffer = std::make_unique<BufferHandle>();
        memset(buffer.get(), 0, sizeof(BufferHandle));
        BufferHandle& h = *buffer;
        h.header.version = sizeof(native_handle_t);
        h.header.numFds = kHandleNumFds;
        h.header.numInts = (sizeof(BufferHandle) - sizeof(native_handle_t)) / sizeof(int) -
                           kHandleNumFds;
        h.fd = data.fd;
        h.attributeFd = -1;
        h.magic = kHandleMagic;
        h.flags = kHandleFlagDmaBuf;
        h.width = kWidth;
        h.height = kHeight;
        h.format = format;
        h.producerUsage = usage;
        h.internalFormat = format;
        h.allocFormat = format;
        h.byteStride = stride;
        h.allocWidth = stride;
        h.allocHeight = kHeight;
        h.size = size;
        h.stride = stride;
        h.layerCount = 1;
    }
    return true;
}

bool IrisCamera::blocked() {
    std::string value;
    return ::android::base::ReadFileToString(kBlockedPath, &value) && value[0] == '1';
}

bool IrisCamera::open(CameraParams* params) {
    if (blocked()) {
        LOG(INFO) << "a camera is in use";
        return false;
    }
    if (!load()) return false;

    hw_device_t* device = nullptr;
    int ret = mModule->common.methods->open(&mModule->common, kCameraIdString, &device);
    if (ret != 0 || device == nullptr) {
        LOG(ERROR) << "cannot open the iris camera: " << ret;
        return false;
    }
    mDevice = reinterpret_cast<camera3_device_t*>(device);
    mDeviceError = false;
    mPending = false;
    mFrameNumber = 0;

    ret = mDevice->ops->initialize(mDevice, this);
    if (ret != 0) {
        LOG(ERROR) << "camera initialize: " << ret;
        close();
        return false;
    }

    mStream = {};
    mStream.stream_type = CAMERA3_STREAM_OUTPUT;
    mStream.width = kWidth;
    mStream.height = kHeight;
    mStream.format = kFormatY8;
    mStream.usage = GRALLOC_USAGE_SW_READ_OFTEN;
    camera3_stream_t* streams[] = {&mStream};
    camera3_stream_configuration_t config = {};
    config.num_streams = 1;
    config.streams = streams;
    config.operation_mode = CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE;
    ret = mDevice->ops->configure_streams(mDevice, &config);
    if (ret != 0) {
        LOG(ERROR) << "camera configure_streams: " << ret;
        close();
        return false;
    }

    mTemplate = mDevice->ops->construct_default_request_settings(mDevice,
                                                                 CAMERA3_TEMPLATE_PREVIEW);
    if (mTemplate == nullptr || !readParams(params) ||
        irOnTime().count() <= 0 || !allocateBuffers(mStream.usage, mStream.format)) {
        close();
        return false;
    }
    return true;
}

std::chrono::milliseconds IrisCamera::irOnTime() const {
    camera_metadata_ro_entry_t entry = {};
    if (mTemplate == nullptr ||
        find_camera_metadata_ro_entry(mTemplate, mTags.maxTime, &entry) != 0 || entry.count < 1) {
        return std::chrono::milliseconds(0);
    }
    return std::chrono::milliseconds(entry.data.i32[0]);
}

void IrisCamera::close() {
    if (mDevice != nullptr) {
        mDevice->ops->flush(mDevice);
        mDevice->common.close(&mDevice->common);
        mDevice = nullptr;
    }
    mTemplate = nullptr;
    if (mSettings != nullptr) {
        free_camera_metadata(mSettings);
        mSettings = nullptr;
    }
    for (auto& buffer : mBuffers) {
        if (buffer != nullptr) ::close(buffer->fd);
        buffer.reset();
    }
}

const camera_metadata_t* IrisCamera::settingsFor(const CameraParams& params) {
    if (mSettings != nullptr) free_camera_metadata(mSettings);
    mSettings = allocate_camera_metadata(get_camera_metadata_entry_count(mTemplate) + 16,
                                         get_camera_metadata_data_count(mTemplate) + 512);
    if (mSettings == nullptr || append_camera_metadata(mSettings, mTemplate) != 0) return nullptr;

    bool ok = true;
    auto set = [&](uint32_t tag, const void* data) {
        camera_metadata_entry_t entry;
        if (find_camera_metadata_entry(mSettings, tag, &entry) == 0) {
            ok &= update_camera_metadata_entry(mSettings, entry.index, data, 1, nullptr) == 0;
        } else {
            ok &= add_camera_metadata_entry(mSettings, tag, data, 1) == 0;
        }
    };
    // Exposure and gain come from the trustlet, not from the camera's own auto exposure.
    const uint8_t aeMode = ANDROID_CONTROL_AE_MODE_OFF;
    const int64_t exposure = params.current[PARAM_EXPOSURE_NS];
    const int64_t width = params.current[PARAM_PULSE_WIDTH_NS];
    const int64_t delay = params.current[PARAM_PULSE_DELAY_NS];
    set(ANDROID_CONTROL_AE_MODE, &aeMode);
    set(ANDROID_SENSOR_EXPOSURE_TIME, &exposure);
    set(mTags.shootingMode, &kShootingModeIris);
    set(mTags.gain, &params.current[PARAM_GAIN]);
    set(mTags.current, &params.current[PARAM_LED_CURRENT]);
    set(mTags.pulseDelay, &delay);
    set(mTags.pulseWidth, &width);
    return ok ? mSettings : nullptr;
}

int IrisCamera::capture(const CameraParams& params) {
    if (mDevice == nullptr) return -1;

    const BufferHandle& target = *mBuffers[mFrameNumber % kNumBuffers];
    buffer_handle_t handle = &target.header;
    camera3_stream_buffer_t buffer = {};
    buffer.stream = &mStream;
    buffer.buffer = &handle;
    buffer.status = CAMERA3_BUFFER_STATUS_OK;
    buffer.acquire_fence = -1;
    buffer.release_fence = -1;

    camera3_capture_request_t request = {};
    request.frame_number = mFrameNumber++;
    request.settings = settingsFor(params);
    request.num_output_buffers = 1;
    request.output_buffers = &buffer;
    if (request.settings == nullptr) {
        LOG(ERROR) << "cannot build the capture settings";
        return -1;
    }

    {
        std::lock_guard<std::mutex> lock(mLock);
        mPending = true;
        mBufferOk = false;
    }
    const int ret = mDevice->ops->process_capture_request(mDevice, &request);
    if (ret != 0) {
        LOG(ERROR) << "capture request: " << ret;
        return -1;
    }

    std::unique_lock<std::mutex> lock(mLock);
    if (!mDone.wait_for(lock, kFrameTimeout, [this] { return !mPending || mDeviceError; })) {
        LOG(ERROR) << "no frame from the iris camera";
        return -1;
    }
    return mBufferOk && !mDeviceError ? target.fd : -1;
}

void IrisCamera::onResult(const camera3_callback_ops_t* ops,
                          const camera3_capture_result_t* result) {
    IrisCamera* self = static_cast<IrisCamera*>(const_cast<camera3_callback_ops_t*>(ops));
    for (uint32_t i = 0; i < result->num_output_buffers; i++) {
        const camera3_stream_buffer_t& buffer = result->output_buffers[i];
        bool ok = buffer.status == CAMERA3_BUFFER_STATUS_OK;
        if (buffer.release_fence >= 0) {
            ok &= sync_wait(buffer.release_fence, 1000) == 0;
            ::close(buffer.release_fence);
        }
        std::lock_guard<std::mutex> lock(self->mLock);
        self->mBufferOk = ok;
        self->mPending = false;
        self->mDone.notify_all();
    }
}

void IrisCamera::onNotify(const camera3_callback_ops_t* ops, const camera3_notify_msg_t* msg) {
    IrisCamera* self = static_cast<IrisCamera*>(const_cast<camera3_callback_ops_t*>(ops));
    if (msg->type != CAMERA3_MSG_ERROR) return;
    LOG(ERROR) << "camera error " << msg->message.error.error_code;
    if (msg->message.error.error_code == CAMERA3_MSG_ERROR_DEVICE) {
        std::lock_guard<std::mutex> lock(self->mLock);
        self->mDeviceError = true;
        self->mDone.notify_all();
    }
}

}  // namespace aidl::vendor::lineage::biometrics::iris
