/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
#define LOG_TAG "vendor.amd.hardware.d9isp"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "Isp.h"

using aidl::vendor::amd::hardware::d9isp::Isp;

int main() {
    android::base::InitLogging(nullptr, android::base::LogdLogger(android::base::SYSTEM));
    ABinderProcess_setThreadPoolMaxThreadCount(2);

    auto isp = ndk::SharedRefBase::make<Isp>();
    for (const auto& p : isp->scan())
        LOG(INFO) << "pipeline " << p.index << ": " << p.videoNode << " (camera " << p.cameraId << ", sensor "
                  << p.sensor << ")";

    const std::string instance = std::string(Isp::descriptor) + "/default";
    binder_status_t status = AServiceManager_addService(isp->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK) << "addService " << instance;
    LOG(INFO) << instance << " registered";

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // not reached
}
