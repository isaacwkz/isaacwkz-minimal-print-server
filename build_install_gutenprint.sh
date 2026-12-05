#!/bin/bash
set -euo pipefail

host="${1:?"Usage: $0 <host>"}"

BUILDX_BAKE_ENTITLEMENTS_FS=0 docker buildx bake guten-print

if ssh ${host} "mkdir ~/tmp"
then
    echo "Created ~/tmp folder"
fi

scp bin/lib/gutenprint-5.3.5-arm64.tar.gz \
    utils/install_gutenprint.sh ${host}:~/tmp

if ssh ${host} 'bash -c "./tmp/install_gutenprint.sh"'
then 
    echo "Install successful"
else
    echo "Install failed"
fi

ssh ${host} "rm -fr ~/tmp"
