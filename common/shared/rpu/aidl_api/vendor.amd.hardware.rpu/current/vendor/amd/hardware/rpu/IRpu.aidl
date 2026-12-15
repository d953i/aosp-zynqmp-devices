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
///////////////////////////////////////////////////////////////////////////////
// THIS FILE IS IMMUTABLE. DO NOT EDIT IN ANY CASE.                          //
///////////////////////////////////////////////////////////////////////////////

// This file is a snapshot of an AIDL file. Do not edit it manually. There are
// two cases:
// 1). this is a frozen version file - do not edit this in any case.
// 2). this is a 'current' file. If you make a backwards compatible change to
//     the interface (from the latest frozen version), the build system will
//     prompt you to update this file with `m <name>-update-api`.
//
// You must not make a backward incompatible change to any AIDL file built
// with the aidl_interface module type with versions property set. The module
// type is used to build AIDL files in a way that they can be used across
// independently updatable components of the system. If a device is shipped
// with such a backward incompatible change, it has a high risk of breaking
// later when a module using the interface is updated, e.g., Mainline modules.

package vendor.amd.hardware.rpu;
@VintfStability
interface IRpu {
  int getCoreCount();
  vendor.amd.hardware.rpu.RpuCoreInfo getCoreInfo(int core);
  void start(int core, String firmware);
  void stop(int core);
  byte[] transact(int core, in byte[] request, int timeoutMs);
  const int ERROR_INVALID_CORE = 1;
  const int ERROR_SYSFS = 2;
  const int ERROR_BAD_STATE = 3;
  const int ERROR_NO_FIRMWARE = 4;
  const int ERROR_NO_ENDPOINT = 5;
  const int ERROR_TIMEOUT = 6;
  const int ERROR_IO = 7;
  const int MAX_MESSAGE_SIZE = 496;
}
