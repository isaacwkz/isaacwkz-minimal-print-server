# Kickpi K11C (RK3566) — Custom Debian 12 Golden Image Build Guide

This document records the complete, reproducible workflow used to build a clean, framework-free Debian 12 ("Bookworm") `arm64` golden image (`debian12-rootfs.img`) for the **Kickpi K11C (RK3566)** without relying on third-party build systems such as `ophub` or `unifreq`.

---

## Architecture & Partition Strategy

To preserve full hardware compatibility (device tree, U-Boot SPL/DDR initialization, and Rockchip `6.1.141` kernel drivers) while keeping the root filesystem clean and maintainable:

* **Vendor Boot & System Assets (Extracted from Official Kickpi Firmware):**
  * `MiniLoaderAll.bin` — Maskrom DDR/USB loader
  * `parameter.txt` — GPT partition table layout
  * `uboot.img` — Vendor U-Boot bootloader
  * `misc.img` — Boot control / recovery flags
  * `boot.img` — Kickpi Linux `6.1.141` kernel image + DTB
  * `recovery.img` — Vendor recovery image
  * `vendor.img` — Vendor kernel modules and Wi-Fi/BT/GPU firmware blobs
* **Custom Root Filesystem (`debian12-rootfs.img`):**
  * Built from scratch on an `x86_64` Ubuntu host using `debootstrap` + `qemu-user-static`.
  * Links `/lib/modules` and `/lib/firmware` directly to the vendor directories so the `6.1.141` kernel loads drivers cleanly.

---

## Step 1: Prepare the Ubuntu Host & Extract Vendor Assets

Install required cross-bootstrapping and Rockchip flashing dependencies on your Ubuntu workstation:

```bash
sudo apt update && sudo apt install -y \
  debootstrap \
  qemu-user-static \
  binfmt-support \
  e2fsprogs \
  rkdeveloptool
```

Set up your working directory and extract the official Kickpi firmware image so the vendor partition binaries (`MiniLoaderAll.bin`, `parameter.txt`, `uboot.img`, `misc.img`, `boot.img`, `recovery.img`, `vendor.img`) are placed under `~/k11c-build/unpacked/Image/`.

---

## Step 2: Bootstrap the Base Debian 12 (`arm64`) Root Filesystem

Create a blank `ext4` filesystem image (sized generously enough to hold the base system plus the C development toolchain) and run two-stage `debootstrap`:

```bash
mkdir -p ~/k11c-build/new-mnt
cd ~/k11c-build

# Create a 3.5 GB blank rootfs image
dd if=/dev/zero of=debian12-rootfs.img bs=1M count=3584
mkfs.ext4 -F -L rootfs debian12-rootfs.img

# Mount the image
sudo mount -o loop debian12-rootfs.img new-mnt

# Stage 1: Download and unpack base Debian 12 Bookworm arm64 packages
sudo debootstrap --arch=arm64 --foreign bookworm new-mnt http://deb.debian.org/debian

# Copy QEMU static binary for cross-architecture chroot execution
sudo cp /usr/bin/qemu-aarch64-static new-mnt/usr/bin/

# Stage 2: Complete package configuration inside chroot
sudo chroot new-mnt /debootstrap/debootstrap --second-stage
```

---

## Step 3: Mount Virtual Filesystems & Enter `chroot`

Bind `/dev`, `/dev/pts`, `/proc`, `/sys`, and `/run` so `apt`, `useradd`, `locales`, and `systemd` tools function properly inside the container:

```bash
for dir in dev dev/pts proc sys run; do
  sudo mount --bind /$dir ~/k11c-build/new-mnt/$dir
done

sudo chroot ~/k11c-build/new-mnt /bin/bash
```

*(All commands in **Steps 4 through 11** are executed inside this `chroot` shell unless noted otherwise.)*

---

## Step 4: Configure APT Sources, Locales, Timezone, and Core Packages

1. **Configure Debian 12 Bookworm repositories:**
   ```bash
   cat << 'EOF' > /etc/apt/sources.list
   deb http://deb.debian.org/debian bookworm main contrib non-free non-free-firmware
   deb http://deb.debian.org/debian bookworm-updates main contrib non-free non-free-firmware
   deb http://security.debian.org/debian-security bookworm-security main contrib non-free non-free-firmware
   EOF
   ```

2. **Install core system utilities, SSH, networking, mDNS, and NTP client:**
   ```bash
   apt update && apt install -y \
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
   ```
   *Notes on package choices:*
   * `systemd-sysv` provides `/sbin/reboot`, `/sbin/poweroff`, and `/sbin/shutdown`.
   * `haveged` supplies early boot entropy so SSH host-key generation never blocks on Rockchip's RNG.
   * `avahi-daemon` advertises `<hostname>.local` over mDNS.
   * `chrony` runs in client-only mode to synchronize time over the internet.
   * `cups` provide the CUPS print daemon, `lpinfo`/`lpstat` CLI tools, and runtime libraries required by `print-server`, `print-cli-client`, and Gutenprint (installing `cups` here also creates the `lpadmin` group).

3. **Generate `en_US.UTF-8` locale (eliminates Perl/APT locale warnings):**
   ```bash
   sed -i 's/^# *\(en_US.UTF-8 UTF-8\)/\1/' /etc/locale.gen
   locale-gen
   update-locale LANG=en_US.UTF-8
   ```

4. **Set timezone (`Asia/Singapore`):**
   ```bash
   ln -sf /usr/share/zoneinfo/Asia/Singapore /etc/localtime
   echo "Asia/Singapore" > /etc/timezone
   ```

5. **Enable the CUPS printing service:**
   ```bash
   systemctl enable cups.service
   ```

---

## Step 5: Link Vendor Modules & Firmware

Ensure `/lib/modules` and `/lib/firmware` resolve to the vendor partitions mounted/provided by Kickpi's `vendor.img` layout so `modprobe` and kernel firmware loaders find all `6.1.141` drivers:

```bash
# Link or verify vendor module/firmware paths according to your fstab/vendor mount layout
# (Adjust target path if vendor.img mounts at /vendor or /lib/modules directly)
ln -sfn /vendor/lib/modules /lib/modules
ln -sfn /vendor/etc/firmware /lib/firmware
```

---

## Step 6: Configure Hostname, mDNS, and User `$PATH`

1. **Set hostname and `/etc/hosts`:**
   ```bash
   echo "<kickpi-sbc>" > /etc/hostname

   cat << 'EOF' > /etc/hosts
   127.0.0.1       localhost
   127.0.1.1       <kickpi-sbc>

   ::1             localhost ip6-localhost ip6-loopback
   ff02::1         ip6-allnodes
   ff02::2         ip6-allrouters
   EOF
   ```

2. **Expose `/usr/sbin` and `/sbin` in non-root users' `$PATH`:**
   ```bash
   echo 'export PATH="$PATH:/usr/sbin:/sbin"' >> /etc/profile
   ```

---

## Step 7: Create Pre-Configured User Account & `sudo` Access

Create a non-root administrative user with hardware and CUPS administration group memberships (`sudo`, `adm`, `dialout`, `plugdev`, `netdev`, `lpadmin`) and pre-installed SSH authorized keys:

```bash
# Create user with home directory and bash shell
useradd -m -s /bin/bash -G sudo,adm,dialout,plugdev,netdev,lpadmin <user>

# If updating an existing user on a running system (log out and back in for group changes to apply):
sudo usermod -aG lpadmin $USER

# Set initial user password
echo "<user>:your_password" | chpasswd

# Pre-install SSH public key
mkdir -p /home/<user>/.ssh
cat << 'EOF' > /home/<user>/.ssh/authorized_keys
ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAI... your_public_key_here
EOF

chown -R <user>:<user> /home/<user>/.ssh
chmod 700 /home/<user>/.ssh
chmod 600 /home/<user>/.ssh/authorized_keys

# Optional: Enable passwordless sudo for deployment automation
echo "<user> ALL=(ALL) NOPASSWD:ALL" > /etc/sudoers.d/010-<user>-nopasswd
chmod 440 /etc/sudoers.d/010-<user>-nopasswd
visudo -cf /etc/sudoers.d/010-<user>-nopasswd
```

*(Note: `lpadmin` membership allows `lpinfo`, `print-cli-client`, and `print-server` to query USB printer devices and manage CUPS queues without requiring `sudo`.)*

---

## Step 8: Configure SSH Hardening & First-Boot Host Key Regeneration

1. **Harden `sshd` configuration:**
   ```bash
   cat << 'EOF' > /etc/ssh/sshd_config.d/99-hardening.conf
   PermitRootLogin prohibit-password
   PasswordAuthentication no
   PubkeyAuthentication yes
   EOF
   ```

2. **Strip baked-in host keys and create a first-boot generator unit:**
   Deleting `/etc/ssh/ssh_host_*` ensures every flashed board generates unique SSH host keys on initial boot (using `haveged` for instant entropy and creating `/run/sshd` beforehand):
   ```bash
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
   ```

---

## Step 9: Configure NTP Client (`chrony`)

Configure `chrony` strictly as an internet NTP client (no listening UDP port `123` server sockets) with immediate clock stepping on boot (`makestep`) for boards without a battery-backed RTC:

```bash
cat << 'EOF' > /etc/chrony/conf.d/10-ntp-client.conf
pool 0.sg.pool.ntp.org iburst
pool 1.sg.pool.ntp.org iburst
server time.cloudflare.com iburst
server time.google.com iburst

makestep 1.0 3
EOF

chronyd -p -f /etc/chrony/chrony.conf
systemctl enable chrony.service
```

---

## Step 10: Install Native C Development Toolchain & Headers

Install GCC, Make, CMake, Ninja, debuggers, and Linux userspace/SBC hardware headers:

```bash
apt install -y \
  build-essential \
  cmake \
  ninja-build \
  pkg-config \
  gdb \
  strace \
  ltrace \
  valgrind \
  git \
  linux-libc-dev \
  libgpiod-dev \
  libi2c-dev \
  libudev-dev \
  libcups2-dev \
  libusb-1.0-0-dev \
  libssl-dev
```

*(Note: Debian 12 ships **Python 3.11** as the system Python. If a newer Python interpreter is required later, install it via `uv` or `make altinstall` rather than replacing `/usr/bin/python3`.)*

---

## Step 11: Apply eMMC Wear Protection & Automatic Rootfs Expansion

1. **Force `systemd-journald` logs to stay in volatile RAM (`tmpfs`):**
   ```bash
   rm -rf /var/log/journal

   mkdir -p /etc/systemd/journald.conf.d
   cat << 'EOF' > /etc/systemd/journald.conf.d/10-volatile.conf
   [Journal]
   Storage=volatile
   RuntimeMaxUse=64M
   RuntimeMaxFileSize=8M
   EOF
   ```

2. **Mount `/tmp` and `/var/tmp` in `tmpfs` and tune `ext4` commit intervals:**
   ```bash
   cat << 'EOF' > /etc/fstab
   /dev/root       /           ext4    defaults,noatime,nodiratime,commit=600,errors=remount-ro  0 1
   tmpfs           /tmp        tmpfs   mode=1777,nosuid,nodev,size=256M                        0 0
   tmpfs           /var/tmp    tmpfs   mode=1777,nosuid,nodev,size=128M                        0 0
   EOF
   ```

3. **Reduce kernel dirty-page writeback frequency (`sysctl`):**
   *(Note: Kickpi's `6.1.141` kernel does not enable `CONFIG_ZRAM` or `CONFIG_NF_CONNTRACK`, so `zram-tools` and `ufw` are omitted and `vm.swappiness` is set to `1`.)*
   ```bash
   cat << 'EOF' > /etc/sysctl.d/99-emmc-wear.conf
   vm.dirty_writeback_centisecs = 1500
   vm.dirty_expire_centisecs = 3000
   vm.swappiness = 1
   EOF
   ```

4. **Auto-expand the root filesystem to fill the eMMC partition on first boot:**
   ```bash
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
   ```

---

## Step 12: Clean Up, Seal, and Unmount the Golden Image

Inside `chroot`, purge APT caches, temporary files, and the QEMU static binary, then exit:

```bash
apt clean
rm -rf /var/lib/apt/lists/* /tmp/* /var/tmp/* /usr/bin/qemu-aarch64-static
exit
```

On the Ubuntu workstation, unmount all bind mounts, detach the loop image, and verify filesystem integrity:

```bash
for dir in run sys proc dev/pts dev; do
  sudo umount ~/k11c-build/new-mnt/$dir
done
sync
sudo umount ~/k11c-build/new-mnt
e2fsck -f ~/k11c-build/debian12-rootfs.img
```

---

## Step 13: Flash to Any Kickpi K11C Board (`rkdeveloptool`)

Place the target K11C into **Maskrom** mode, connect via USB-C/OTG to your Ubuntu host, and flash the deployment bundle:

```bash
cd ~/k11c-build

sudo rkdeveloptool db unpacked/Image/MiniLoaderAll.bin
sudo rkdeveloptool gpt unpacked/Image/parameter.txt
sudo rkdeveloptool wlx uboot unpacked/Image/uboot.img
sudo rkdeveloptool wlx misc unpacked/Image/misc.img
sudo rkdeveloptool wlx boot unpacked/Image/boot.img
sudo rkdeveloptool wlx recovery unpacked/Image/recovery.img
sudo rkdeveloptool wlx vendor unpacked/Image/vendor.img
sudo rkdeveloptool wlx rootfs debian12-rootfs.img
sudo rkdeveloptool rd
```

---

## Step 14: Post-Boot Verification Checklist

Once the K11C boots on your local network, connect via mDNS (`ssh <user>@<kickpi-sbc>.local`) and verify all subsystems:

```bash
# 1. Confirm zero failed systemd units
systemctl --failed

# 2. Verify eMMC wear protection (mount options, tmpfs, volatile journal, sysctl)
findmnt -n -o SOURCE,FSTYPE,OPTIONS /
df -h /tmp /var/tmp /run/log/journal
ls -ld /var/log/journal 2>&1
sysctl vm.dirty_writeback_centisecs vm.dirty_expire_centisecs vm.swappiness

# 3. Verify internet NTP sync (client-only)
chronyc tracking
chronyc sources -v

# 4. Verify C compiler toolchain
gcc --version

# 5. Verify CUPS service and non-root lpadmin access
systemctl status cups.service --no-pager
groups | grep lpadmin
lpinfo -v
```
