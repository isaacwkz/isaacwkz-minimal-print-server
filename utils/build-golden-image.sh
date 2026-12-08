#!/bin/bash
set -euo pipefail

if [ "$(id -u)" -ne 0 ]; then
  echo "Error: this script must be run as root (e.g. sudo -E $0)." >&2
  exit 1
fi

: "${SBC_USER:?"SBC_USER environment variable is required"}"
: "${SBC_PASSWORD:?"SBC_PASSWORD environment variable is required"}"
: "${SBC_SSH_PUBKEY:?"SBC_SSH_PUBKEY environment variable is required"}"
: "${SBC_HOSTNAME:?"SBC_HOSTNAME environment variable is required"}"

SBC_TIMEZONE="${SBC_TIMEZONE:-Asia/Singapore}"
IMAGE_SIZE_MB="${IMAGE_SIZE_MB:-3584}"
OUTPUT_DIR="${OUTPUT_DIR:-./output}"

for cmd in debootstrap mkfs.ext4 e2fsck resize2fs dumpe2fs xz truncate; do
  if ! command -v "${cmd}" >/dev/null 2>&1; then
    echo "Error: required command '${cmd}' not found." >&2
    exit 1
  fi
done

copy_qemu=false
if grep -qE '^flags:.*F' /proc/sys/fs/binfmt_misc/qemu-aarch64 2>/dev/null; then
  copy_qemu=false
elif [ -x /usr/bin/qemu-aarch64-static ]; then
  copy_qemu=true
else
  echo "Error: arm64 binfmt_misc (F flag) or /usr/bin/qemu-aarch64-static is required." >&2
  echo "Install qemu-user-binfmt (or qemu-user-static + binfmt-support)." >&2
  exit 1
fi

mkdir -p "${OUTPUT_DIR}"
OUTPUT_DIR="$(cd "${OUTPUT_DIR}" && pwd)"

work_dir="$(mktemp -d)"
mnt="${work_dir}/mnt"
img="${work_dir}/debian12-rootfs.img"
mkdir -p "${mnt}"

unmount_all() {
  for sub in run sys proc dev/pts dev; do
    if mountpoint -q "${mnt}/${sub}"; then
      umount "${mnt}/${sub}" || umount -lf "${mnt}/${sub}" || true
    fi
  done
  if mountpoint -q "${mnt}"; then
    umount "${mnt}" || umount -lf "${mnt}" || true
  fi
}

cleanup() {
  unmount_all
  rm -rf "${work_dir}"
}
trap cleanup EXIT

run_e2fsck() {
  local rc=0
  e2fsck -f -y "$1" || rc=$?
  if [ "${rc}" -gt 1 ]; then
    echo "Error: e2fsck failed with exit code ${rc}" >&2
    return "${rc}"
  fi
}

echo "Creating ${IMAGE_SIZE_MB} MiB ext4 rootfs image..."
dd if=/dev/zero of="${img}" bs=1M count="${IMAGE_SIZE_MB}" status=none
mkfs.ext4 -F -L rootfs "${img}" >/dev/null

mount -o loop "${img}" "${mnt}"

echo "Running debootstrap stage 1 (arm64 bookworm)..."
debootstrap --arch=arm64 --foreign bookworm "${mnt}" http://deb.debian.org/debian

if [ "${copy_qemu}" = true ]; then
  cp /usr/bin/qemu-aarch64-static "${mnt}/usr/bin/"
fi

echo "Running debootstrap stage 2 under QEMU..."
chroot "${mnt}" /debootstrap/debootstrap --second-stage

echo "Mounting virtual filesystems..."
for dir in dev dev/pts proc sys run; do
  mount --bind "/${dir}" "${mnt}/${dir}"
done

cp -L /etc/resolv.conf "${mnt}/etc/resolv.conf"

# Prevent package postinst scripts from starting services inside chroot.
cat << 'EOF' > "${mnt}/usr/sbin/policy-rc.d"
#!/bin/sh
exit 101
EOF
chmod +x "${mnt}/usr/sbin/policy-rc.d"

echo "Configuring Debian 12 system inside chroot..."
env -i \
  PATH="/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin" \
  DEBIAN_FRONTEND=noninteractive \
  SBC_USER="${SBC_USER}" \
  SBC_PASSWORD="${SBC_PASSWORD}" \
  SBC_SSH_PUBKEY="${SBC_SSH_PUBKEY}" \
  SBC_HOSTNAME="${SBC_HOSTNAME}" \
  SBC_TIMEZONE="${SBC_TIMEZONE}" \
  chroot "${mnt}" /bin/bash -s <<'CHROOT_EOF'
set -euo pipefail

# Step 4: APT sources, core packages, locale, timezone, CUPS
cat << 'EOF' > /etc/apt/sources.list
deb http://deb.debian.org/debian bookworm main contrib non-free non-free-firmware
deb http://deb.debian.org/debian bookworm-updates main contrib non-free non-free-firmware
deb http://security.debian.org/debian-security bookworm-security main contrib non-free non-free-firmware
EOF

apt-get update
apt-get install -y --no-install-recommends \
  systemd-sysv \
  locales \
  sudo \
  openssh-server \
  haveged \
  network-manager \
  avahi-daemon \
  chrony \
  ca-certificates \
  curl \
  wget \
  gnupg \
  htop \
  tmux \
  usbutils \
  cups \
  i2c-tools \
  gpiod \
  vim

sed -i 's/^# *\(en_US.UTF-8 UTF-8\)/\1/' /etc/locale.gen
locale-gen
update-locale LANG=en_US.UTF-8

ln -sf "/usr/share/zoneinfo/${SBC_TIMEZONE}" /etc/localtime
echo "${SBC_TIMEZONE}" > /etc/timezone

systemctl enable cups.service

# Step 5: Link vendor kernel modules and firmware
rm -rf /lib/modules /lib/firmware
ln -sfn /vendor/lib/modules /lib/modules
ln -sfn /vendor/etc/firmware /lib/firmware

# Step 6: Hostname, hosts, and sbin PATH
echo "${SBC_HOSTNAME}" > /etc/hostname
cat << EOF > /etc/hosts
127.0.0.1       localhost
127.0.1.1       ${SBC_HOSTNAME}

::1             localhost ip6-localhost ip6-loopback
ff02::1         ip6-allnodes
ff02::2         ip6-allrouters
EOF

echo 'export PATH="$PATH:/usr/sbin:/sbin"' >> /etc/profile

# Step 7: Pre-configured user account, groups (including lpadmin), SSH key, sudo
useradd -m -s /bin/bash -G sudo,adm,dialout,plugdev,netdev,lpadmin "${SBC_USER}"
printf '%s:%s\n' "${SBC_USER}" "${SBC_PASSWORD}" | chpasswd

mkdir -p "/home/${SBC_USER}/.ssh"
printf '%s\n' "${SBC_SSH_PUBKEY}" > "/home/${SBC_USER}/.ssh/authorized_keys"
chown -R "${SBC_USER}:${SBC_USER}" "/home/${SBC_USER}/.ssh"
chmod 700 "/home/${SBC_USER}/.ssh"
chmod 600 "/home/${SBC_USER}/.ssh/authorized_keys"

echo "${SBC_USER} ALL=(ALL) NOPASSWD:ALL" > "/etc/sudoers.d/010-${SBC_USER}-nopasswd"
chmod 440 "/etc/sudoers.d/010-${SBC_USER}-nopasswd"
visudo -cf "/etc/sudoers.d/010-${SBC_USER}-nopasswd"

# Step 8: SSH hardening and first-boot host key regeneration
cat << 'EOF' > /etc/ssh/sshd_config.d/99-hardening.conf
PermitRootLogin prohibit-password
PasswordAuthentication no
PubkeyAuthentication yes
EOF

rm -f /etc/ssh/ssh_host_*

cat << 'EOF' > /etc/systemd/system/regenerate-ssh-host-keys.service
[Unit]
Description=Regenerate SSH host keys on first boot
Before=ssh.service
After=haveged.service local-fs.target
ConditionPathExistsGlob=!/etc/ssh/ssh_host_*_key

[Service]
Type=oneshot
ExecStartPre=/bin/mkdir -p /run/sshd
ExecStart=/usr/bin/ssh-keygen -A
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
EOF

systemctl enable haveged.service
systemctl enable regenerate-ssh-host-keys.service
systemctl enable ssh.service

# Step 9: NTP client (chrony)
cat << 'EOF' > /etc/chrony/conf.d/10-ntp-client.conf
pool 0.sg.pool.ntp.org iburst
pool 1.sg.pool.ntp.org iburst
server time.cloudflare.com iburst
server time.google.com iburst

makestep 1.0 3
EOF

chronyd -p -f /etc/chrony/chrony.conf
systemctl enable chrony.service

# Step 10: Native C/C++ development toolchain & headers
apt-get install -y --no-install-recommends \
  build-essential \
  cmake \
  ninja-build \
  pkg-config \
  gdb \
  strace \
  valgrind \
  git \
  linux-libc-dev \
  libgpiod-dev \
  libi2c-dev \
  libudev-dev \
  libcups2-dev \
  libssl-dev

# Step 11: eMMC wear protection & first-boot rootfs expansion
rm -rf /var/log/journal
mkdir -p /etc/systemd/journald.conf.d
cat << 'EOF' > /etc/systemd/journald.conf.d/10-volatile.conf
[Journal]
Storage=volatile
RuntimeMaxUse=64M
RuntimeMaxFileSize=8M
EOF

cat << 'EOF' > /etc/fstab
/dev/root       /           ext4    defaults,noatime,nodiratime,commit=600,errors=remount-ro  0 1
tmpfs           /tmp        tmpfs   mode=1777,nosuid,nodev,size=256M                        0 0
tmpfs           /var/tmp    tmpfs   mode=1777,nosuid,nodev,size=128M                        0 0
EOF

cat << 'EOF' > /etc/sysctl.d/99-emmc-wear.conf
vm.dirty_writeback_centisecs = 1500
vm.dirty_expire_centisecs = 3000
vm.swappiness = 1
EOF

cat << 'EOF' > /etc/systemd/system/resize-rootfs.service
[Unit]
Description=Expand root filesystem to full eMMC partition on first boot
After=local-fs.target
ConditionPathExists=/etc/resize-rootfs-needed

[Service]
Type=oneshot
ExecStart=/bin/sh -c '/sbin/resize2fs $(/bin/findmnt -n -o SOURCE /) && /bin/rm -f /etc/resize-rootfs-needed'
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
EOF

touch /etc/resize-rootfs-needed
systemctl enable resize-rootfs.service

# Step 12: Clean up caches and temporary files
apt-get clean
rm -rf /var/lib/apt/lists/* /tmp/* /var/tmp/*
CHROOT_EOF

rm -f "${mnt}/usr/sbin/policy-rc.d" "${mnt}/usr/bin/qemu-aarch64-static"

echo "Unmounting image..."
unmount_all

echo "Shrinking rootfs image with resize2fs -M..."
run_e2fsck "${img}"
resize2fs -M "${img}"

block_count=$(dumpe2fs -h "${img}" 2>/dev/null | awk '/^Block count:/ {print $3}')
block_size=$(dumpe2fs -h "${img}" 2>/dev/null | awk '/^Block size:/ {print $3}')
min_bytes=$((block_count * block_size))
# Leave 32 MiB headroom so first boot before resize-rootfs.service completes never runs out of space.
target_bytes=$((min_bytes + 32 * 1024 * 1024))

truncate -s "${target_bytes}" "${img}"
resize2fs "${img}"
run_e2fsck "${img}"

echo "Compressing image with xz..."
xz -T0 -6 -c "${img}" > "${OUTPUT_DIR}/debian12-rootfs.img.xz"

if [ -n "${SUDO_UID:-}" ] && [ -n "${SUDO_GID:-}" ]; then
  chown "${SUDO_UID}:${SUDO_GID}" "${OUTPUT_DIR}" "${OUTPUT_DIR}/debian12-rootfs.img.xz"
fi

ls -lh "${OUTPUT_DIR}/debian12-rootfs.img.xz"
