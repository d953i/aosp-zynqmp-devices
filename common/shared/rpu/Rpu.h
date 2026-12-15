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

#pragma once

#include <aidl/vendor/amd/hardware/rpu/BnRpu.h>
#include <android-base/unique_fd.h>

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace aidl::vendor::amd::hardware::rpu {

// vendor.amd.hardware.rpu over Linux remoteproc (/sys/class/remoteproc/remoteprocN) and the rpmsg_char devices
// (/dev/rpmsgN) of each core's "rpmsg-raw" endpoint.
class Rpu : public BnRpu {
  public:
    Rpu();

    ndk::ScopedAStatus getCoreCount(int32_t* _aidl_return) override;
    ndk::ScopedAStatus getCoreInfo(int32_t core, RpuCoreInfo* _aidl_return) override;
    ndk::ScopedAStatus start(int32_t core, const std::string& firmware) override;
    ndk::ScopedAStatus stop(int32_t core) override;
    ndk::ScopedAStatus transact(int32_t core, const std::vector<uint8_t>& request, int32_t timeoutMs,
                                std::vector<uint8_t>* _aidl_return) override;

    // Starts the cores listed in ro.vendor.rpu.autostart (e.g. "0" or "0,1") that are offline.
    void autostart();

  private:
    struct Core {
        int index = 0;              // core number
        std::string sysfs;          // /sys/class/remoteproc/remoteprocN
        std::string devpath;        // its real path under /sys/devices
        std::mutex lock;            // start/stop/transact of this core
        android::base::unique_fd fd;  // open /dev/rpmsgN
        std::string fdPath;         // which /dev/rpmsgN fd is
    };

    Core* getCore(int32_t core);
    std::string readAttr(const Core& c, const char* attr) const;
    bool writeAttr(const Core& c, const char* attr, const std::string& value, std::string* error) const;
    std::string endpointDevice(const Core& c) const;
    ndk::ScopedAStatus startLocked(Core& c, const std::string& firmware);

    std::vector<std::unique_ptr<Core>> mCores;
};

}  // namespace aidl::vendor::amd::hardware::rpu
