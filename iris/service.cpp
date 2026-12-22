/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "Iris.h"

using aidl::vendor::lineage::biometrics::iris::Iris;

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();

    std::shared_ptr<Iris> iris = ndk::SharedRefBase::make<Iris>();
    const std::string instance = std::string(Iris::descriptor) + "/default";
    const binder_status_t status =
            AServiceManager_addService(iris->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK) << "cannot register " << instance;

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // not reached
}
