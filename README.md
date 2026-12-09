# Minimal Print Server

HTTP print server (`print-server`) and CLI utility (`print-cli-client`) for parallel, load-balanced printing across Canon SELPHY CP1500 printers via CUPS and Gutenprint 5.3.5 on an ARM64 SBC.

## Prerequisites

- **Target SBC:** Pre-flashed with the blank golden image (see [SBC Image Set Up Guide](docs/SBC%20Image%20Set%20Up%20Guide.md) if building an image from scratch), reachable over SSH with a user that has `sudo` access and belongs to the `lpadmin` group.
- **Development machine:** `docker` (with `docker buildx`), `ssh`, and `scp`.
- **Repository with submodules initialized:**

```bash
git clone --recursive <repo-url>
# Or, if already cloned:
git submodule update --init --recursive
```

## 1. Build and Install Gutenprint

From the repository root on your development machine, run:

```bash
./build-install-gutenprint.sh <host>
```

`<host>` is your SSH target (for example `user@<sbc-ip>` or an `~/.ssh/config` host alias).

This script cross-compiles Gutenprint 5.3.5 for `arm64` via `docker buildx bake guten-print`, uploads `gutenprint-5.3.5-arm64.tar.gz` and `utils/install-gutenprint.sh` to the SBC, extracts the libraries/drivers into `/`, runs `ldconfig`, and restarts `cups`.

## 2. Build and Deploy Binaries & Services

Next, build the ARM64 binaries and deploy the systemd units:

```bash
./build-and-push.sh <host>
```

This script:

1. Cross-compiles `print-server` and `print-cli-client` for `arm64` (`docker buildx bake`) and copies them to `~/bin/` on the SBC.
2. Installs/updates, enables, and starts the systemd units from `utils/`:
   - `mount-sdcard.service` — mounts `/dev/mmcblk1p1` at `/mnt/sdcard` on boot and ensures `/mnt/sdcard/print-store` and `/mnt/sdcard/dev-tmp` exist.
   - `printer-auto-enable.timer` & `printer-auto-enable.service` — polls every 20 seconds and re-enables any disabled CUPS queues.
   - `print-server.service` — runs `~/bin/print-server` on port `8080` and verifies that it becomes active.

## 3. First-Time Printer Setup (`print-cli-client`)

Connect and power on your Canon SELPHY CP1500 printer(s) via USB, SSH into the SBC, and configure each CUPS queue using `~/bin/print-cli-client`.

1. **List connected USB printers** and copy each `gutenprint53+usb://...` device URI:

   ```bash
   ~/bin/print-cli-client -l
   ```

2. **Add each printer** as `print-queue-<N>` (starting from `1`):

   ```bash
   ~/bin/print-cli-client -a 1 -d "gutenprint53+usb://canon-cp1500/<serial>"
   ~/bin/print-cli-client -a 2 -d "gutenprint53+usb://canon-cp1500/<serial>"
   ```

   `-a N` configures `print-queue-N` using the `gutenprint.5.3://canon-cp1500/expert` driver, sets `printer-error-policy=retry-current-job`, and sets the queue enabled and accepting jobs.

3. **Verify the configured CUPS queues:**

   ```bash
   ~/bin/print-cli-client -q
   ```

4. **Restart `print-server.service`** so it discovers the newly added queues:

   ```bash
   sudo systemctl restart print-server.service
   ```

   > **Note:** `print-server` discovers `print-queue-<N>` queues once at startup, so you must restart `print-server.service` after adding or removing queues.

5. **Optional test print** (images must be `1200x1800`):

   ```bash
   ~/bin/print-cli-client -p 1 -i /path/to/image.png -n 1
   ```

### `print-cli-client` Reference

| Command | Description |
| --- | --- |
| `print-cli-client -l` | List connected USB printer devices and their URIs |
| `print-cli-client -q` | List configured CUPS print queues |
| `print-cli-client -a N -d URI` | Add printer as `print-queue-N` using device `URI` |
| `print-cli-client -r NAME` | Remove a CUPS queue by full name (e.g. `print-queue-1`) |
| `print-cli-client -e N` | Manually enable/resume `print-queue-N` |
| `print-cli-client -p N -i PATH [-n COPIES]` | Submit test print job(s) to `print-queue-N` (default copies: `1`) |
| `print-cli-client -c N` | Show pending copy count on `print-queue-N` |
| `print-cli-client -h` | Show CLI help message |

## Verification & Maintenance

- **HTTP health check** (from another machine on the network):

  ```bash
  curl http://<sbc-ip>:8080/status
  # Returns JSON with server status, total pending/completed job counts, and per-queue status/counts
  ```

- **Check services and logs on the SBC:**

  ```bash
  sudo systemctl status print-server.service
  sudo systemctl list-timers printer-auto-enable.timer
  journalctl -u print-server.service -f
  ```

- **Run unit tests locally via Docker:**

  ```bash
  BUILDX_BAKE_ENTITLEMENTS_FS=0 docker buildx bake utest
  ```
