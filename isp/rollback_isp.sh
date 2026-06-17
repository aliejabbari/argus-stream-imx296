#!/bin/bash
# Roll back the IMX296 ISP override installed by install_isp.sh.

set -euo pipefail

SETTINGS_DIR="/var/nvidia/nvcam/settings"
DST="${SETTINGS_DIR}/camera_overrides.isp"
BACKUP_DIR="${SETTINGS_DIR}/backup_imx296_isp"
STATE_FILE="${BACKUP_DIR}/last_install_state"

BACKUP_FILE=""

if [ -f "$STATE_FILE" ]; then
    # shellcheck disable=SC1090
    . "$STATE_FILE"
    BACKUP_FILE="${backup:-}"
fi

if [ -n "$BACKUP_FILE" ] && [ -f "$BACKUP_FILE" ]; then
    echo "Restoring previous ISP override:"
    echo "  ${BACKUP_FILE}"
    sudo install -m 0644 "$BACKUP_FILE" "$DST"
else
    if [ -f "$DST" ]; then
        echo "No previous ISP backup recorded. Removing installed override:"
        echo "  ${DST}"
        sudo rm -f "$DST"
    else
        echo "No installed ISP override found."
    fi
fi

echo "Restarting nvargus-daemon..."
sudo systemctl restart nvargus-daemon
echo "Done."

