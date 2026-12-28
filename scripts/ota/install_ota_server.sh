#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Install or update the OTA server as a systemd service (zynqmp-ota) on this machine: install_ota_server.sh [port]
# It runs as the calling user, may only read $OTA_ROOT (default ~/ota_zynqmp) and starts with the machine.
# Remove: sudo systemctl disable --now zynqmp-ota; sudo rm /etc/systemd/system/zynqmp-ota.service /usr/local/lib/zynqmp-ota -r
set -e
SRC=$(cd $(dirname $0); pwd)
PORT=${1:-8090}
OTA_ROOT=${OTA_ROOT:-$HOME/ota_zynqmp}
[ "$(id -u)" != 0 ] || { echo "run it as the user who builds, not as root (it calls sudo itself)"; exit 1; }
case $PORT in ''|*[!0-9]*) echo "port: a number"; exit 1 ;; esac
if ! systemctl is-active -q zynqmp-ota && ss -ltnH "sport = :$PORT" | grep -q .; then
    echo "port $PORT is in use by another program: install_ota_server.sh <other port>"; exit 1
fi
mkdir -p $OTA_ROOT
sudo install -D -m 644 $SRC/ota_server.py /usr/local/lib/zynqmp-ota/ota_server.py
sudo tee /etc/systemd/system/zynqmp-ota.service > /dev/null <<EOF
[Unit]
Description=OTA server for the ZynqMP Android boards
After=network.target

[Service]
User=$(id -un)
ExecStart=/usr/bin/python3 -u /usr/local/lib/zynqmp-ota/ota_server.py --root $OTA_ROOT --port $PORT
Restart=on-failure
RestartSec=5
NoNewPrivileges=yes
ProtectSystem=strict
ProtectHome=tmpfs
BindReadOnlyPaths=$OTA_ROOT
PrivateTmp=yes
PrivateDevices=yes
CapabilityBoundingSet=
RestrictAddressFamilies=AF_INET AF_INET6
MemoryMax=256M

[Install]
WantedBy=multi-user.target
EOF
sudo systemctl daemon-reload
sudo systemctl enable -q zynqmp-ota
sudo systemctl restart zynqmp-ota
sleep 1
systemctl is-active zynqmp-ota || { systemctl status --no-pager zynqmp-ota; exit 1; }
echo "OTA server: http://$(hostname -I | cut -d' ' -f1):$PORT, folder $OTA_ROOT, log: journalctl -u zynqmp-ota"