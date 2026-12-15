/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
#define LOG_TAG "vendor.amd.hardware.eeprom"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include "Eeprom.h"

using aidl::vendor::amd::hardware::eeprom::Eeprom;

int main() {
    android::base::InitLogging(nullptr, android::base::LogdLogger(android::base::SYSTEM));
    ABinderProcess_setThreadPoolMaxThreadCount(0);

    auto eeprom = ndk::SharedRefBase::make<Eeprom>();
    const std::string instance = std::string(Eeprom::descriptor) + "/default";
    binder_status_t status = AServiceManager_addService(eeprom->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK) << "addService " << instance;
    LOG(INFO) << instance << " registered";

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // not reached
}
