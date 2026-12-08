#!/bin/bash
set -euo pipefail

SUDO=""
if [ "$(id -u)" -ne 0 ]; then
  SUDO="sudo"
fi

${SUDO} mkdir -p /mnt/sdcard
if ! mountpoint -q /mnt/sdcard; then
  ${SUDO} mount -o uid=1000,gid=1000 /dev/mmcblk1p1 /mnt/sdcard
fi
${SUDO} mkdir -p /mnt/sdcard/print-store /mnt/sdcard/dev-tmp
${SUDO} chown 1000:1000 /mnt/sdcard/print-store /mnt/sdcard/dev-tmp 2>/dev/null || true
