/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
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

package vendor.amd.hardware.d9isp;
@VintfStability
interface IIsp {
  vendor.amd.hardware.d9isp.IspPipeline[] getPipelines();
  vendor.amd.hardware.d9isp.IspControl[] getControls(int pipeline);
  long setControl(int pipeline, int id, long value);
  void setControls(int pipeline, in int[] ids, in long[] values);
  void resetControls(int pipeline);
  vendor.amd.hardware.d9isp.IspStatusEntry[] getStatus(int pipeline);
  void clearErrors(int pipeline);
  int readRegister(int pipeline, int offset);
  void writeRegister(int pipeline, int offset, int value);
}
