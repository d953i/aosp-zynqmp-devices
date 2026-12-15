/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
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
