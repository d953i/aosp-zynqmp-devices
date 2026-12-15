/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
#pragma once

#include <mutex>
#include <string>
#include <vector>

#include <aidl/vendor/amd/hardware/eeprom/BnEeprom.h>

namespace aidl::vendor::amd::hardware::eeprom {

class Eeprom : public BnEeprom {
  public:
    Eeprom();

    ndk::ScopedAStatus getInfo(EepromInfo* info) override;
    ndk::ScopedAStatus getBoardId(BoardId* id) override;
    ndk::ScopedAStatus read(int32_t offset, int32_t length, std::vector<uint8_t>* data) override;
    ndk::ScopedAStatus write(int32_t offset, const std::vector<uint8_t>& data) override;

  private:
    // finds the at24 device; false while there is none
    bool find();
    // EX_NONE, EX_UNSUPPORTED_OPERATION or EX_ILLEGAL_ARGUMENT
    ndk::ScopedAStatus check(int64_t offset, int64_t length);
    // 0 or an errno
    int readAt(size_t offset, uint8_t* data, size_t length);

    std::mutex mLock;
    std::string mPath;  // .../eeprom, empty: not found
    EepromInfo mInfo;
};

}  // namespace aidl::vendor::amd::hardware::eeprom
