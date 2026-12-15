/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
#define LOG_TAG "vendor.amd.hardware.rpu"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "Rpu.h"

using aidl::vendor::amd::hardware::rpu::Rpu;

int main() {
    android::base::InitLogging(nullptr, android::base::LogdLogger(android::base::SYSTEM));
    ABinderProcess_setThreadPoolMaxThreadCount(2);

    auto rpu = ndk::SharedRefBase::make<Rpu>();
    const std::string instance = std::string(Rpu::descriptor) + "/default";
    binder_status_t status = AServiceManager_addService(rpu->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK) << "addService " << instance;
    LOG(INFO) << instance << " registered";

    rpu->autostart();

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // not reached
}
