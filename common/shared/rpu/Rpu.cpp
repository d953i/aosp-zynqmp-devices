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

#include "Rpu.h"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android-base/strings.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <thread>

using android::base::ReadFileToString;
using android::base::StringPrintf;
using android::base::Trim;
using android::base::unique_fd;
using android::base::WriteStringToFile;

namespace aidl::vendor::amd::hardware::rpu {

namespace {

constexpr char kRemoteprocClass[] = "/sys/class/remoteproc";
constexpr char kRpmsgClass[] = "/sys/class/rpmsg";
constexpr char kFirmwareDir[] = "/vendor/firmware";
constexpr char kEndpointName[] = "rpmsg-raw";
constexpr int kRpmsgBufSize = 512;

ndk::ScopedAStatus error(int32_t code, const std::string& message) {
    LOG(WARNING) << message;
    return ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(code, message.c_str());
}

std::string realPath(const std::string& path) {
    char buf[PATH_MAX];
    return realpath(path.c_str(), buf) ? std::string(buf) : std::string();
}

// Entries of a directory whose names start with prefix and continue with digits, sorted by that number
std::vector<std::pair<int, std::string>> numberedEntries(const char* dir, const char* prefix) {
    std::vector<std::pair<int, std::string>> out;
    std::unique_ptr<DIR, decltype(&closedir)> d(opendir(dir), closedir);
    if (!d) return out;
    const size_t n = strlen(prefix);
    while (dirent* e = readdir(d.get())) {
        const char* name = e->d_name;
        if (strncmp(name, prefix, n) != 0 || name[n] == '\0') continue;
        char* end = nullptr;
        long num = strtol(name + n, &end, 10);
        if (*end != '\0') continue;  // e.g. rpmsg_ctrl0
        out.emplace_back(static_cast<int>(num), name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

RpuState parseState(const std::string& s) {
    if (s == "offline") return RpuState::OFFLINE;
    if (s == "running") return RpuState::RUNNING;
    if (s == "suspended") return RpuState::SUSPENDED;
    if (s == "crashed") return RpuState::CRASHED;
    if (s == "attached") return RpuState::ATTACHED;
    if (s == "detached") return RpuState::DETACHED;
    if (s == "deleted") return RpuState::DELETED;
    return RpuState::UNKNOWN;
}

bool validFirmwareName(const std::string& fw) {
    return !fw.empty() && fw.size() < 128 && fw.find('/') == std::string::npos && fw != "." && fw != "..";
}

}  // namespace

Rpu::Rpu() {
    for (const auto& [num, name] : numberedEntries(kRemoteprocClass, "remoteproc")) {
        auto c = std::make_unique<Core>();
        c->index = static_cast<int>(mCores.size());
        c->sysfs = StringPrintf("%s/%s", kRemoteprocClass, name.c_str());
        c->devpath = realPath(c->sysfs);
        LOG(INFO) << "core " << c->index << ": " << c->sysfs << " (" << readAttr(*c, "name") << ", "
                  << readAttr(*c, "state") << ")";
        mCores.push_back(std::move(c));
    }
    if (mCores.empty()) LOG(WARNING) << "no remoteproc devices in " << kRemoteprocClass;
}

Rpu::Core* Rpu::getCore(int32_t core) {
    if (core < 0 || core >= static_cast<int32_t>(mCores.size())) return nullptr;
    return mCores[core].get();
}

std::string Rpu::readAttr(const Core& c, const char* attr) const {
    std::string v;
    if (!ReadFileToString(c.sysfs + "/" + attr, &v)) return std::string();
    return Trim(v);
}

bool Rpu::writeAttr(const Core& c, const char* attr, const std::string& value, std::string* err) const {
    const std::string path = c.sysfs + "/" + attr;
    if (WriteStringToFile(value, path)) return true;
    *err = StringPrintf("write '%s' to %s: %s", value.c_str(), path.c_str(), strerror(errno));
    return false;
}

// /dev/rpmsgN of the rpmsg_char device whose sysfs path is below this core's remoteproc device
std::string Rpu::endpointDevice(const Core& c) const {
    if (c.devpath.empty()) return std::string();
    const std::string prefix = c.devpath + "/";
    for (const auto& [num, name] : numberedEntries(kRpmsgClass, "rpmsg")) {
        const std::string dir = StringPrintf("%s/%s", kRpmsgClass, name.c_str());
        if (realPath(dir).rfind(prefix, 0) != 0) continue;
        std::string epName;
        if (ReadFileToString(dir + "/name", &epName) && Trim(epName) != kEndpointName) continue;
        return "/dev/" + name;
    }
    return std::string();
}

ndk::ScopedAStatus Rpu::getCoreCount(int32_t* _aidl_return) {
    *_aidl_return = static_cast<int32_t>(mCores.size());
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Rpu::getCoreInfo(int32_t core, RpuCoreInfo* _aidl_return) {
    Core* c = getCore(core);
    if (!c) return error(ERROR_INVALID_CORE, StringPrintf("no core %d", core));
    _aidl_return->core = core;
    _aidl_return->name = readAttr(*c, "name");
    _aidl_return->state = parseState(readAttr(*c, "state"));
    _aidl_return->firmware = readAttr(*c, "firmware");
    _aidl_return->endpointAvailable =
            _aidl_return->state == RpuState::RUNNING && !endpointDevice(*c).empty();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Rpu::startLocked(Core& c, const std::string& firmware) {
    std::string fw = firmware;
    if (fw.empty()) {
        fw = android::base::GetProperty(StringPrintf("ro.vendor.rpu.core%d.firmware", c.index), "");
        if (fw.empty()) fw = readAttr(c, "firmware");
    }
    if (!validFirmwareName(fw)) return error(ERROR_NO_FIRMWARE, "invalid firmware name '" + fw + "'");
    const std::string fwPath = StringPrintf("%s/%s", kFirmwareDir, fw.c_str());
    if (access(fwPath.c_str(), R_OK) != 0)
        return error(ERROR_NO_FIRMWARE, StringPrintf("%s: %s", fwPath.c_str(), strerror(errno)));

    const std::string state = readAttr(c, "state");
    if (state != "offline")
        return error(ERROR_BAD_STATE, StringPrintf("core %d is %s, not offline", c.index, state.c_str()));

    std::string err;
    if (!writeAttr(c, "firmware", fw, &err) || !writeAttr(c, "state", "start", &err))
        return error(ERROR_SYSFS, err);
    c.fd.reset();
    c.fdPath.clear();
    LOG(INFO) << "core " << c.index << " started with " << fw;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Rpu::start(int32_t core, const std::string& firmware) {
    Core* c = getCore(core);
    if (!c) return error(ERROR_INVALID_CORE, StringPrintf("no core %d", core));
    std::lock_guard<std::mutex> l(c->lock);
    return startLocked(*c, firmware);
}

ndk::ScopedAStatus Rpu::stop(int32_t core) {
    Core* c = getCore(core);
    if (!c) return error(ERROR_INVALID_CORE, StringPrintf("no core %d", core));
    std::lock_guard<std::mutex> l(c->lock);
    c->fd.reset();
    c->fdPath.clear();
    const std::string state = readAttr(*c, "state");
    if (state == "offline") return ndk::ScopedAStatus::ok();
    std::string err;
    if (!writeAttr(*c, "state", "stop", &err)) return error(ERROR_SYSFS, err);
    LOG(INFO) << "core " << core << " stopped";
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Rpu::transact(int32_t core, const std::vector<uint8_t>& request, int32_t timeoutMs,
                                 std::vector<uint8_t>* _aidl_return) {
    Core* c = getCore(core);
    if (!c) return error(ERROR_INVALID_CORE, StringPrintf("no core %d", core));
    if (request.empty() || request.size() > static_cast<size_t>(MAX_MESSAGE_SIZE))
        return error(ERROR_IO, StringPrintf("request size %zu not in 1..%d", request.size(), MAX_MESSAGE_SIZE));
    if (timeoutMs < 0) timeoutMs = 0;

    std::lock_guard<std::mutex> l(c->lock);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    auto remainingMs = [&] {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline -
                                                                          std::chrono::steady_clock::now());
        return std::max<int64_t>(0, left.count());
    };

    // The endpoint appears a few ms after the firmware announces it; wait for it within the timeout
    std::string dev = endpointDevice(*c);
    while (dev.empty() && remainingMs() > 0) {
        const std::string state = readAttr(*c, "state");
        if (state != "running")
            return error(ERROR_BAD_STATE, StringPrintf("core %d is %s, not running", core, state.c_str()));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        dev = endpointDevice(*c);
    }
    if (dev.empty()) return error(ERROR_NO_ENDPOINT, StringPrintf("core %d: no %s endpoint", core, kEndpointName));

    if (c->fd.get() < 0 || c->fdPath != dev) {
        c->fd.reset(open(dev.c_str(), O_RDWR | O_CLOEXEC | O_NONBLOCK));
        if (c->fd.get() < 0) return error(ERROR_IO, StringPrintf("open %s: %s", dev.c_str(), strerror(errno)));
        c->fdPath = dev;
    }

    uint8_t buf[kRpmsgBufSize];
    // Drop replies that arrived after an earlier transact() timed out
    while (read(c->fd.get(), buf, sizeof(buf)) > 0) {
    }

    ssize_t n = TEMP_FAILURE_RETRY(write(c->fd.get(), request.data(), request.size()));
    if (n != static_cast<ssize_t>(request.size())) {
        const std::string msg = StringPrintf("write %s: %s", dev.c_str(), n < 0 ? strerror(errno) : "short");
        c->fd.reset();
        c->fdPath.clear();
        return error(ERROR_IO, msg);
    }

    pollfd p = {.fd = c->fd.get(), .events = POLLIN, .revents = 0};
    int r = TEMP_FAILURE_RETRY(poll(&p, 1, static_cast<int>(remainingMs())));
    if (r == 0) return error(ERROR_TIMEOUT, StringPrintf("core %d: no reply in %d ms", core, timeoutMs));
    if (r < 0 || (p.revents & (POLLERR | POLLHUP | POLLNVAL))) {
        c->fd.reset();
        c->fdPath.clear();
        return error(ERROR_IO, StringPrintf("poll %s: %s", dev.c_str(), r < 0 ? strerror(errno) : "hangup"));
    }
    n = TEMP_FAILURE_RETRY(read(c->fd.get(), buf, sizeof(buf)));
    if (n < 0) return error(ERROR_IO, StringPrintf("read %s: %s", dev.c_str(), strerror(errno)));
    _aidl_return->assign(buf, buf + n);
    return ndk::ScopedAStatus::ok();
}

void Rpu::autostart() {
    const std::string list = android::base::GetProperty("ro.vendor.rpu.autostart", "");
    for (const std::string& item : android::base::Split(list, ",")) {
        int core = 0;
        if (Trim(item).empty() || !android::base::ParseInt(Trim(item), &core)) continue;
        Core* c = getCore(core);
        if (!c) {
            LOG(WARNING) << "autostart: no core " << core;
            continue;
        }
        std::lock_guard<std::mutex> l(c->lock);
        if (readAttr(*c, "state") != "offline") continue;
        auto status = startLocked(*c, "");
        if (!status.isOk()) LOG(ERROR) << "autostart core " << core << ": " << status.getDescription();
    }
}

}  // namespace aidl::vendor::amd::hardware::rpu
