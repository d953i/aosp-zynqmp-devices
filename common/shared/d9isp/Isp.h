/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
#pragma once

#include <aidl/vendor/amd/hardware/d9isp/BnIsp.h>

#include <mutex>
#include <string>
#include <vector>

namespace aidl::vendor::amd::hardware::d9isp {

// vendor.amd.hardware.d9isp over the d9isp video capture nodes (/dev/videoN whose driver is "d9isp"): the
// driver's V4L2 controls (VIDIOC_QUERY_EXT_CTRL / G_EXT_CTRLS / S_EXT_CTRLS) and D9ISP_IOC_G_INFO. Each call opens
// the node anew, next to the camera HAL's own open file (V4L2 allows any number; controls are not tied to it).
class Isp : public BnIsp {
  public:
    ndk::ScopedAStatus getPipelines(std::vector<IspPipeline>* _aidl_return) override;
    ndk::ScopedAStatus getControls(int32_t pipeline, std::vector<IspControl>* _aidl_return) override;
    ndk::ScopedAStatus setControl(int32_t pipeline, int32_t id, int64_t value, int64_t* _aidl_return) override;
    ndk::ScopedAStatus setControls(int32_t pipeline, const std::vector<int32_t>& ids,
                                   const std::vector<int64_t>& values) override;
    ndk::ScopedAStatus resetControls(int32_t pipeline) override;
    ndk::ScopedAStatus getStatus(int32_t pipeline, std::vector<IspStatusEntry>* _aidl_return) override;
    ndk::ScopedAStatus clearErrors(int32_t pipeline) override;
    ndk::ScopedAStatus readRegister(int32_t pipeline, int32_t offset, int32_t* _aidl_return) override;
    ndk::ScopedAStatus writeRegister(int32_t pipeline, int32_t offset, int32_t value) override;

    // /dev/video* scan (also used by the service at start, for its log)
    std::vector<IspPipeline> scan();

  private:
    ndk::ScopedAStatus openPipeline(int32_t pipeline, int* fd);

    std::mutex mLock;
    std::vector<IspPipeline> mPipelines;  // last scan
};

}  // namespace aidl::vendor::amd::hardware::d9isp
