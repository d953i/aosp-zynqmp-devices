/*
 * ZynqMP VCU H.264/HEVC decoder as Codec2 components (c2.vcu.avc.decoder, c2.vcu.hevc.decoder) on AMD's vcu-ctrl-sw
 * (vendor/amd/external/vcu-ctrl-sw, /dev/allegroDecodeIP of the al5d driver). See C2VcuDec.cpp.
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */

#pragma once

#include <memory>

#include <C2Component.h>

namespace android {

// A C2ComponentStore with the VCU decoder components in front of |other| (the V4L2 store with the encoder): every
// other name, the store-wide calls and the parameter reflection go to |other| too.
std::shared_ptr<C2ComponentStore> CreateVcuDecComponentStore(std::shared_ptr<C2ComponentStore> other);

}  // namespace android
