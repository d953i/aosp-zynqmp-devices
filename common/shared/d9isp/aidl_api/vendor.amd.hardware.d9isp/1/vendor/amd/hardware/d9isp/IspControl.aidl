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
parcelable IspControl {
  int id;
  String name;
  int type;
  long minimum;
  long maximum;
  long step;
  long defaultValue;
  long value;
  int flags;
  String[] menu;
  String block;
  boolean bypass;
  const int TYPE_INTEGER = 1;
  const int TYPE_BOOLEAN = 2;
  const int TYPE_MENU = 3;
  const int TYPE_BUTTON = 4;
  const int TYPE_INTEGER64 = 5;
  const int TYPE_INTEGER_MENU = 9;
  const int FLAG_GRABBED = 0x0002;
  const int FLAG_READ_ONLY = 0x0004;
  const int FLAG_INACTIVE = 0x0010;
  const int FLAG_VOLATILE = 0x0080;
}
