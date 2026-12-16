#!/usr/bin/env bash
# install-system.sh — one-time system setup for xbox-dj-midi (requires sudo).
#
#   * Installs Mixxx (Arch: pacman).
#   * Installs the udev rule granting access to the Xbox DJ dongle 1a34:f517.
#
# Safe to re-run: pacman --needed skips installed packages; the udev rule is
# rewritten identically.
set -euo pipefail

if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
    echo "error: do not run this script as root; it calls sudo itself" >&2
    exit 1
fi

command -v sudo >/dev/null 2>&1 || {
    echo "error: sudo not found" >&2
    exit 1
}

echo "==> Installing Mixxx..."
sudo pacman -S --needed --noconfirm mixxx

echo "==> Installing udev rule for the Xbox DJ dongle (1a34:f517)..."
sudo tee /etc/udev/rules.d/99-xbox-dj-dongle.rules >/dev/null <<'EOF'
SUBSYSTEM=="usb", ATTR{idVendor}=="1a34", ATTR{idProduct}=="f517", MODE="0666"
EOF

echo "==> Reloading udev rules..."
sudo udevadm control --reload-rules
sudo udevadm trigger

echo
echo "Done. Unplug the Xbox DJ dongle, wait ~5 s, plug it back in."
echo "Then verify with: xbox-dj-midi --check-device"
