#!/bin/bash
set -euo pipefail

host="${1:?"Usage: $0 <host>"}"

BUILDX_BAKE_ENTITLEMENTS_FS=0 docker buildx bake

if ssh ${host} 'pkill print-server'
then
	echo "print-server process killed on ${host}"
fi

echo "Copying binary to ${host}..."
scp bin/print-server bin/print-cli-client ${host}:~/bin

