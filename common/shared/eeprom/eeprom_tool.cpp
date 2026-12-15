/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
/*
 * eeprom_tool: test client of vendor.amd.hardware.eeprom (as root)
 *   eeprom_tool id                        board name, revision, serial number, MAC address
 *   eeprom_tool dump [offset [length]]    hex dump (default: all)
 *   eeprom_tool write <offset> <hex>...   e.g. write 0x100 de ad be ef; the factory ID area is refused
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

#include <aidl/vendor/amd/hardware/eeprom/IEeprom.h>
#include <android/binder_manager.h>

using aidl::vendor::amd::hardware::eeprom::BoardId;
using aidl::vendor::amd::hardware::eeprom::EepromInfo;
using aidl::vendor::amd::hardware::eeprom::IEeprom;

static int fail(const char* what, const ndk::ScopedAStatus& status) {
    fprintf(stderr, "%s: %s\n", what, status.getDescription().c_str());
    return 1;
}

int main(int argc, char** argv) {
    const std::string command = argc > 1 ? argv[1] : "";
    if (command != "id" && command != "dump" && !(command == "write" && argc > 3)) {
        fprintf(stderr, "usage: %s id | dump [offset [length]] | write <offset> <hex byte>...\n", argv[0]);
        return 2;
    }
    const std::string instance = std::string(IEeprom::descriptor) + "/default";
    auto eeprom = IEeprom::fromBinder(ndk::SpAIBinder(AServiceManager_checkService(instance.c_str())));
    if (!eeprom) {
        fprintf(stderr, "no %s\n", instance.c_str());
        return 1;
    }
    EepromInfo info;
    if (auto s = eeprom->getInfo(&info); !s.isOk()) return fail("getInfo", s);

    if (command == "id") {
        BoardId id;
        if (auto s = eeprom->getBoardId(&id); !s.isOk()) return fail("getBoardId", s);
        printf("EEPROM    %s at %s, %d bytes, first %d read-only\n", info.type.c_str(), info.device.c_str(), info.size,
               info.protectedSize);
        printf("board     %s rev %s\nserial    %s\nMAC       %s\n", id.name.c_str(), id.revision.c_str(),
               id.serialNumber.c_str(), id.macAddress.c_str());
        return 0;
    }

    const int offset = argc > 2 ? static_cast<int>(strtol(argv[2], nullptr, 0)) : 0;
    if (command == "dump") {
        const int length = argc > 3 ? static_cast<int>(strtol(argv[3], nullptr, 0)) : info.size - offset;
        std::vector<uint8_t> data;
        if (auto s = eeprom->read(offset, length, &data); !s.isOk()) return fail("read", s);
        for (size_t i = 0; i < data.size(); i += 16) {
            printf("%04zx:", offset + i);
            const size_t n = std::min<size_t>(16, data.size() - i);
            for (size_t j = 0; j < 16; ++j) j < n ? printf(" %02x", data[i + j]) : printf("   ");
            printf("  ");
            for (size_t j = 0; j < n; ++j) putchar(data[i + j] >= 0x20 && data[i + j] < 0x7f ? data[i + j] : '.');
            putchar('\n');
        }
        return 0;
    }

    std::vector<uint8_t> data;
    for (int i = 3; i < argc; ++i) {
        char* end;
        const long v = strtol(argv[i], &end, 16);
        if (*end || end == argv[i] || v < 0 || v > 255) {
            fprintf(stderr, "not a hex byte: %s\n", argv[i]);
            return 2;
        }
        data.push_back(static_cast<uint8_t>(v));
    }
    if (auto s = eeprom->write(offset, data); !s.isOk()) return fail("write", s);
    printf("%zu bytes written at 0x%x, read back OK\n", data.size(), offset);
    return 0;
}
