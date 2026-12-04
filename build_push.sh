#!/bin/bash
set -euo pipefail

host="${1:?"Usage: $0 <host>"}"

BUILDX_BAKE_ENTITLEMENTS_FS=0 docker buildx bake

scp -r output/print-server/bin/* ${host}:~/bin
