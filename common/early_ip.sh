#!/system/bin/sh
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Early address for adb over Ethernet during boot (debug builds; init.common.rc, persist.vendor.debug.early_ip).
# Usage: early_ip.sh <address/prefix> (the board's DHCP address, e.g. 192.168.1.50/24). Run by init in the su domain.
#
# Until system_server's Ethernet service configures the network, Android's policy routing (netd's ip rules) sends
# every reply to "unreachable" (rule 32000): the board answered neither ping nor adb with only an address set
# (2026-12-12). A rule "from <address> lookup main suppress_prefixlength 0" lets replies use the subnet route of
# the main table (default routes there ignored, so nothing else changes). netd rebuilds its rules when it starts
# and the Ethernet service flushes the address when it takes eth0 over: both are put back every 0.5 s until boot
# completes, then the rule is removed (Android's own routing from then on). 
ADDR=$1
[ -n "$ADDR" ] || exit 1
IP=${ADDR%/*}
ip link set eth0 up
while [ "$(getprop sys.boot_completed)" != 1 ]; do
    ip -4 addr show dev eth0 | grep -q "inet $IP/" || ip addr add $ADDR dev eth0
    ip rule show | grep -q "from $IP lookup main suppress_prefixlength 0" ||
        ip rule add from $IP lookup main suppress_prefixlength 0 priority 9999
    sleep 0.5
done
ip rule del from $IP lookup main suppress_prefixlength 0 priority 9999 2>/dev/null
exit 0
