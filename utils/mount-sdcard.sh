#!/bin/bash
set -euo pipefail

sudo mount -o uid=1000,gid=1000 /dev/mmcblk1p1 /mnt/sdcard
sudo systemctl daemon-reload
