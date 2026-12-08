#!/bin/bash
set -euo pipefail

host="${1:?"Usage: $0 <host>"}"

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${script_dir}"

BUILDX_BAKE_ENTITLEMENTS_FS=0 docker buildx bake guten-print

ssh "${host}" 'mkdir -p ~/gutenprint-tmp'

scp bin/lib/gutenprint-5.3.5-arm64.tar.gz \
    utils/install-gutenprint.sh "${host}:~/gutenprint-tmp/"

if ssh "${host}" 'bash -c "~/gutenprint-tmp/install-gutenprint.sh"'; then
  echo "Install successful"
else
  echo "Install failed"
fi

ssh "${host}" 'rm -rf ~/gutenprint-tmp'
