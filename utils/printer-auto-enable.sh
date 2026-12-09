#!/bin/bash
set -euo pipefail

export PATH="${PATH:+${PATH}:}/usr/local/sbin:/usr/sbin:/sbin"

if ! systemctl is-active --quiet cups.service; then
  exit 0
fi

# `lpstat -p` exits non-zero when no queues exist, so tolerate failure.
disabled_queues=$(LC_ALL=C lpstat -p 2>/dev/null | awk '/^printer / && $3 == "disabled" { print $2 }' || true)

if [ -z "${disabled_queues}" ]; then
  exit 0
fi

while IFS= read -r queue; do
  [ -z "${queue}" ] && continue
  echo "Re-enabling disabled printer queue: ${queue}"
  if ! cupsenable "${queue}"; then
    echo "Failed to re-enable printer queue: ${queue}" >&2
  fi
done <<< "${disabled_queues}"
