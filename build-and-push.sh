#!/bin/bash
set -euo pipefail

host="${1:?"Usage: $0 <host>"}"

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${script_dir}"

BUILDX_BAKE_ENTITLEMENTS_FS=0 docker buildx bake

remote_user=$(ssh "${host}" 'whoami')
remote_home=$(ssh "${host}" 'printf %s "$HOME"')
ssh "${host}" 'mkdir -p ~/bin'

sync_service() {
  local service_name="$1"
  local local_tmp
  local remote_tmp

  local_tmp=$(mktemp)
  sed -e "s|@USER@|${remote_user}|g" -e "s|@HOME@|${remote_home}|g" \
    "utils/${service_name}" > "${local_tmp}"

  remote_tmp=$(ssh "${host}" 'mktemp')
  if ! scp "${local_tmp}" "${host}:${remote_tmp}"; then
    rm -f "${local_tmp}"
    ssh "${host}" "rm -f '${remote_tmp}'" || true
    return 1
  fi
  rm -f "${local_tmp}"

  ssh "${host}" "trap 'rm -f \"${remote_tmp}\"' EXIT
if ! sudo cmp -s '${remote_tmp}' '/etc/systemd/system/${service_name}'; then
  echo 'Installing /etc/systemd/system/${service_name}...'
  sudo install -m 644 -o root -g root '${remote_tmp}' '/etc/systemd/system/${service_name}'
  sudo systemctl daemon-reload
fi"
}

echo "Deploying mount-sdcard script to ${host}..."
scp utils/mount-sdcard.sh "${host}:~/bin/mount-sdcard.sh"
ssh "${host}" 'chmod +x ~/bin/mount-sdcard.sh'

# Ensure mount-sdcard.service exists, stays up-to-date, and is enabled for boot.
sync_service mount-sdcard.service
ssh "${host}" 'sudo systemctl is-enabled --quiet mount-sdcard.service || sudo systemctl enable mount-sdcard.service'

if ssh "${host}" '! mountpoint -q /mnt/sdcard'; then
  echo "Starting mount-sdcard.service on ${host}..."
  ssh "${host}" 'sudo systemctl start mount-sdcard.service'
fi

echo "Deploying printer-auto-enable script to ${host}..."
scp utils/printer-auto-enable.sh "${host}:~/bin/printer-auto-enable.sh"
ssh "${host}" 'chmod +x ~/bin/printer-auto-enable.sh'

# Ensure printer-auto-enable service and timer exist, stay up-to-date, and poll every 20s.
sync_service printer-auto-enable.service
sync_service printer-auto-enable.timer
ssh "${host}" 'sudo systemctl enable --now printer-auto-enable.timer && sudo systemctl restart printer-auto-enable.timer'

if ! ssh "${host}" 'sudo systemctl is-active --quiet printer-auto-enable.timer'; then
  echo "printer-auto-enable.timer failed to start:" >&2
  ssh "${host}" 'sudo systemctl status --no-pager -n 15 printer-auto-enable.timer' >&2 || true
  exit 1
fi

# Deploy print-server and print-cli-client, managing print-server.service.
if ssh "${host}" 'test -f /etc/systemd/system/print-server.service'; then
  echo "Stopping existing print-server.service on ${host}..."
  ssh "${host}" 'sudo systemctl stop print-server.service'

  echo "Copying binaries to ${host}..."
  scp bin/print-server bin/print-cli-client "${host}:~/bin/"

  sync_service print-server.service

  echo "Starting print-server.service on ${host}..."
  ssh "${host}" 'sudo systemctl start print-server.service'
else
  echo "No print-server.service found; stopping any manual instance..."
  ssh "${host}" 'pkill -x print-server || true'

  echo "Copying binaries to ${host}..."
  scp bin/print-server bin/print-cli-client "${host}:~/bin/"

  sync_service print-server.service

  echo "Enabling and starting print-server.service on ${host}..."
  ssh "${host}" 'sudo systemctl enable --now print-server.service'
fi

if ! ssh "${host}" 'sudo systemctl is-active --quiet print-server.service'; then
  echo "print-server.service failed to start:" >&2
  ssh "${host}" 'sudo systemctl status --no-pager -n 15 print-server.service' >&2 || true
  exit 1
fi

echo "Deployment complete; print-server.service and printer-auto-enable.timer are active on ${host}."
