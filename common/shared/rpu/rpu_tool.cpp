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

// Command-line client of vendor.amd.hardware.rpu (run as root on userdebug: su 0 rpu_tool ...)

#include <aidl/vendor/amd/hardware/rpu/IRpu.h>
#include <android/binder_manager.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

using aidl::vendor::amd::hardware::rpu::IRpu;
using aidl::vendor::amd::hardware::rpu::RpuCoreInfo;
using aidl::vendor::amd::hardware::rpu::RpuState;

namespace {

int usage() {
    fprintf(stderr,
            "usage: rpu_tool status\n"
            "       rpu_tool start <core> [firmware]   (file in /vendor/firmware)\n"
            "       rpu_tool stop <core>\n"
            "       rpu_tool info <core>                (firmware's \"info\" reply)\n"
            "       rpu_tool send <core> <text>         (prints the reply)\n"
            "       rpu_tool ping <core> [count] [size] (echo round trips)\n");
    return 2;
}

bool check(const ndk::ScopedAStatus& s, const char* what) {
    if (s.isOk()) return true;
    fprintf(stderr, "%s: %s\n", what, s.getDescription().c_str());
    return false;
}

void printReply(const std::vector<uint8_t>& r) {
    bool text = std::all_of(r.begin(), r.end(), [](uint8_t b) { return b == '\n' || (b >= 0x20 && b < 0x7f); });
    if (text) {
        printf("%.*s\n", static_cast<int>(r.size()), reinterpret_cast<const char*>(r.data()));
        return;
    }
    for (size_t i = 0; i < r.size(); i++) printf("%02x%s", r[i], (i % 16 == 15 || i + 1 == r.size()) ? "\n" : " ");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string instance = std::string(IRpu::descriptor) + "/default";
    auto rpu = IRpu::fromBinder(ndk::SpAIBinder(AServiceManager_waitForService(instance.c_str())));
    if (!rpu) {
        fprintf(stderr, "%s not available\n", instance.c_str());
        return 1;
    }
    const std::string cmd = argv[1];
    const int core = argc > 2 ? atoi(argv[2]) : 0;

    if (cmd == "status") {
        int32_t n = 0;
        if (!check(rpu->getCoreCount(&n), "getCoreCount")) return 1;
        printf("%d core(s)\n", n);
        for (int32_t i = 0; i < n; i++) {
            RpuCoreInfo info;
            if (!check(rpu->getCoreInfo(i, &info), "getCoreInfo")) return 1;
            printf("core %d: %-14s %-9s firmware=%s endpoint=%s\n", i, info.name.c_str(),
                   toString(info.state).c_str(), info.firmware.c_str(), info.endpointAvailable ? "yes" : "no");
        }
        return 0;
    }
    if (argc < 3) return usage();
    if (cmd == "start") return check(rpu->start(core, argc > 3 ? argv[3] : ""), "start") ? 0 : 1;
    if (cmd == "stop") return check(rpu->stop(core), "stop") ? 0 : 1;
    if (cmd == "info" || cmd == "send") {
        const std::string text = cmd == "info" ? "info" : (argc > 3 ? argv[3] : "");
        if (text.empty()) return usage();
        std::vector<uint8_t> reply;
        if (!check(rpu->transact(core, std::vector<uint8_t>(text.begin(), text.end()), 2000, &reply), "transact"))
            return 1;
        printReply(reply);
        return 0;
    }
    if (cmd == "ping") {
        const int count = argc > 3 ? std::max(1, atoi(argv[3])) : 100;
        const int size = argc > 4 ? std::clamp(atoi(argv[4]), 1, static_cast<int>(IRpu::MAX_MESSAGE_SIZE)) : 32;
        std::vector<uint8_t> req(size), reply;
        double minUs = 1e9, maxUs = 0, sumUs = 0;
        for (int i = 0; i < count; i++) {
            for (int j = 0; j < size; j++) req[j] = static_cast<uint8_t>(i + j);
            if (size >= 4 && memcmp(req.data(), "info", 4) == 0) req[0] ^= 0xff;  // not the info command
            auto t0 = std::chrono::steady_clock::now();
            if (!check(rpu->transact(core, req, 1000, &reply), "transact")) return 1;
            double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            if (reply != req) {
                fprintf(stderr, "ping %d: reply differs (%zu bytes)\n", i, reply.size());
                return 1;
            }
            minUs = std::min(minUs, us);
            maxUs = std::max(maxUs, us);
            sumUs += us;
        }
        printf("%d x %d bytes echoed by core %d: min %.0f us, avg %.0f us, max %.0f us\n", count, size, core, minUs,
               sumUs / count, maxUs);
        return 0;
    }
    return usage();
}
