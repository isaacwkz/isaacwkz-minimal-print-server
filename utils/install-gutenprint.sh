#!/bin/bash
set -euo pipefail

cd ~/gutenprint-tmp
sudo tar -xzf ./gutenprint-5.3.5-arm64.tar.gz -C /
sudo ldconfig
sudo systemctl restart cups
