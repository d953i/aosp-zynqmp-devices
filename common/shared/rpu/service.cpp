/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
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
