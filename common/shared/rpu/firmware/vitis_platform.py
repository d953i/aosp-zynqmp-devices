# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Vitis 2025.2: standalone BSP for R5 core 0 with libmetal + OpenAMP (for build.ps1), from a ZCU104 PS XSA.
#   C:\AMDDesignTools\2025.2\Vitis\bin\vitis.bat -s vitis_platform.py <workspace dir> <xsa>
# e.g. vitis.bat -s vitis_platform.py M:\Claude\zcu104_r5\ws M:\Claude\aosp16_bootfw\zcu104_ps_only.xsa
# Vitis' openamp_echo_test app template cannot be used: its lopper step needs OpenAMP channel nodes in the system
# device tree ("could not find host to remote ipi mapping"); build.ps1 compiles the app against this BSP instead.
import os
import sys
import vitis

WS, XSA = sys.argv[1], sys.argv[2]
PLAT, DOM = "zcu104_r5_plat", "standalone_r5_0"

client = vitis.create_client()
client.set_workspace(path=WS)
if os.path.isdir(os.path.join(WS, PLAT)):
    platform = client.get_component(name=PLAT)
else:
    platform = client.create_platform_component(name=PLAT, hw_design=XSA, os="standalone",
                                                cpu="psu_cortexr5_0", domain_name=DOM)
domain = platform.get_domain(DOM)
for lib in ("libmetal", "openamp"):  # xiltimer is in the domain by default
    try:
        domain.set_lib(lib)
    except Exception as e:
        print("library", lib, "not added:", str(e).splitlines()[0])
platform.build()
print("BSP:", os.path.join(WS, PLAT, "psu_cortexr5_0", DOM, "bsp"))
vitis.dispose()
