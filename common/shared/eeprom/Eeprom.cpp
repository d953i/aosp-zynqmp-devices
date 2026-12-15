/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
/*
 * The kernel's at24 driver gives every EEPROM as a file, /sys/bus/i2c/devices/<bus>-<addr>/eeprom: pread/pwrite at the
 * EEPROM address, page writes and write cycles handled there. The bus number depends on the I2C mux and probe order, so
 * the device is searched, not configured.
 */

#define LOG_TAG "vendor.amd.hardware.eeprom"

#include "Eeprom.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/stringprintf.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>

namespace aidl::vendor::amd::hardware::eeprom {

using ::android::base::ReadFileToString;
using ::android::base::StringPrintf;
using ::android::base::Trim;
using ::android::base::unique_fd;

namespace {

constexpr char kI2cDevices[] = "/sys/bus/i2c/devices";

// Board ID of AMD's evaluation boards (U-Boot board/xilinx/common/board.c, "legacy format"), 0xff = empty
constexpr size_t kIdSize = 256;
constexpr size_t kSerialOffset = 0x00, kSerialSize = 20;
constexpr size_t kMacOffset = 0x20, kMacSize = 6;
constexpr size_t kNameOffset = 0xd0, kNameSize = 11;
constexpr size_t kRevisionOffset = 0xe0, kRevisionSize = 3;

// printable characters up to the first other one, without spaces around them
std::string text(const uint8_t* p, size_t size) {
    std::string s;
    for (size_t i = 0; i < size && p[i] >= 0x20 && p[i] < 0x7f; ++i) s += static_cast<char>(p[i]);
    return Trim(s);
}

ndk::ScopedAStatus error(int err, const char* what) {
    PLOG(ERROR) << what;
    return ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(err, strerror(err));
}

}  // namespace

Eeprom::Eeprom() {
    std::lock_guard<std::mutex> lock(mLock);
    if (!find()) LOG(WARNING) << "no EEPROM in " << kI2cDevices;
}

bool Eeprom::find() {
    if (!mPath.empty()) return true;
    std::unique_ptr<DIR, int (*)(DIR*)> dir(opendir(kI2cDevices), closedir);
    if (!dir) {
        PLOG(ERROR) << kI2cDevices;
        return false;
    }
    std::vector<std::string> devices;
    while (dirent* e = readdir(dir.get())) {
        if (e->d_name[0] != '.') devices.push_back(e->d_name);
    }
    std::sort(devices.begin(), devices.end());  // more than one: the lowest bus and address
    for (const std::string& device : devices) {
        const std::string base = std::string(kI2cDevices) + "/" + device;
        struct stat st;
        if (stat((base + "/eeprom").c_str(), &st) != 0 || st.st_size < static_cast<off_t>(kIdSize)) continue;
        std::string type;
        ReadFileToString(base + "/name", &type);
        mInfo.device = device;
        mInfo.type = Trim(type);
        mInfo.size = static_cast<int32_t>(st.st_size);
        mInfo.protectedSize = kIdSize;
        mPath = base + "/eeprom";
        LOG(INFO) << mInfo.type << " " << device << ", " << mInfo.size << " bytes";
        return true;
    }
    return false;
}

ndk::ScopedAStatus Eeprom::check(int64_t offset, int64_t length) {
    if (!find()) return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    if (offset < 0 || length < 0 || offset + length > mInfo.size) {
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(
                EX_ILLEGAL_ARGUMENT,
                StringPrintf("%lld+%lld outside the EEPROM (%d bytes)", static_cast<long long>(offset),
                             static_cast<long long>(length), mInfo.size)
                        .c_str());
    }
    return ndk::ScopedAStatus::ok();
}

int Eeprom::readAt(size_t offset, uint8_t* data, size_t length) {
    unique_fd fd(TEMP_FAILURE_RETRY(open(mPath.c_str(), O_RDONLY | O_CLOEXEC)));
    if (fd < 0) return errno;
    if (!::android::base::ReadFullyAtOffset(fd, data, length, offset)) return errno ? errno : EIO;
    return 0;
}

ndk::ScopedAStatus Eeprom::getInfo(EepromInfo* info) {
    std::lock_guard<std::mutex> lock(mLock);
    if (!find()) return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    *info = mInfo;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Eeprom::getBoardId(BoardId* id) {
    std::lock_guard<std::mutex> lock(mLock);
    if (auto status = check(0, kIdSize); !status.isOk()) return status;
    uint8_t d[kIdSize];
    if (int err = readAt(0, d, sizeof(d))) return error(err, "read board ID");
    id->serialNumber = text(d + kSerialOffset, kSerialSize);
    id->name = text(d + kNameOffset, kNameSize);
    id->revision = text(d + kRevisionOffset, kRevisionSize);
    const uint8_t* m = d + kMacOffset;
    // a unicast address that is not all 0 (0xff.. has the multicast bit)
    if (!(m[0] & 1) && std::any_of(m, m + kMacSize, [](uint8_t b) { return b != 0; })) {
        id->macAddress = StringPrintf("%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Eeprom::read(int32_t offset, int32_t length, std::vector<uint8_t>* data) {
    std::lock_guard<std::mutex> lock(mLock);
    if (auto status = check(offset, length); !status.isOk()) return status;
    data->resize(length);
    if (int err = readAt(offset, data->data(), length)) return error(err, "read");
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Eeprom::write(int32_t offset, const std::vector<uint8_t>& data) {
    std::lock_guard<std::mutex> lock(mLock);
    if (auto status = check(offset, data.size()); !status.isOk()) return status;
    if (offset < mInfo.protectedSize) {
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_SECURITY, "factory board ID is read-only");
    }
    if (data.empty()) return ndk::ScopedAStatus::ok();
    {
        unique_fd fd(TEMP_FAILURE_RETRY(open(mPath.c_str(), O_WRONLY | O_CLOEXEC)));
        if (fd < 0) return error(errno, "open for writing");
        for (size_t done = 0; done < data.size();) {
            ssize_t n = TEMP_FAILURE_RETRY(pwrite(fd, data.data() + done, data.size() - done, offset + done));
            if (n <= 0) return error(n ? errno : EIO, "write");
            done += n;
        }
    }
    std::vector<uint8_t> back(data.size());
    if (int err = readAt(offset, back.data(), back.size())) return error(err, "read back");
    if (back != data) {
        errno = EIO;
        return error(EIO, "data read back differs (write protected?)");
    }
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::vendor::amd::hardware::eeprom
