#!/usr/bin/env bash
# Applies the yahboomK230Adult overlay into a synced kendryte/k230_rtos_sdk workspace.
set -euo pipefail

if [ "$#" -lt 1 ]; then
    echo "Usage: $0 <path-to-k230_rtos_sdk>"
    exit 1
fi

SDK_DIR="$(cd "$1" && pwd)"
PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"

echo "[overlay] Applying yahboomK230Adult into $SDK_DIR ..."

# 1. Install board defconfig
cp "$PROJECT_DIR/sdk_overlay/configs/k230_canmv_yahboom_adult_defconfig" \
   "$SDK_DIR/configs/k230_canmv_yahboom_adult_defconfig"

# 2. Install native C++20 application under src/applications/yahboom_adult_os
APP_DST="$SDK_DIR/src/applications/yahboom_adult_os"
rm -rf "$APP_DST"
mkdir -p "$APP_DST"
cp -r "$PROJECT_DIR/firmware/"* "$APP_DST/"
cp "$PROJECT_DIR/sdk_overlay/applications/yahboom_adult_os/Makefile" "$APP_DST/Makefile"
cp "$PROJECT_DIR/sdk_overlay/applications/yahboom_adult_os/Kconfig" "$APP_DST/Kconfig"

# 3. Register application in src/applications/apps.mk and Kconfig
if ! grep -q "CONFIG_APP_ENABLE_YAHBOOM_ADULT_OS" "$SDK_DIR/src/applications/apps.mk"; then
    echo 'subdirs-$(CONFIG_APP_ENABLE_YAHBOOM_ADULT_OS) += yahboom_adult_os' >> "$SDK_DIR/src/applications/apps.mk"
fi
if [ -f "$SDK_DIR/src/applications/Kconfig" ] && ! grep -q "yahboom_adult_os/Kconfig" "$SDK_DIR/src/applications/Kconfig"; then
    echo 'source "src/applications/yahboom_adult_os/Kconfig"' >> "$SDK_DIR/src/applications/Kconfig"
fi

# 4. Stage hybrid CanMV MicroPython pro scripts for SD card rootfs
SD_SCRIPTS_DST="$SDK_DIR/output/sdcard_overlay/scripts"
mkdir -p "$SD_SCRIPTS_DST"
cp "$PROJECT_DIR/canmv_scripts/"*.py "$SD_SCRIPTS_DST/"

echo "[overlay] Done! Build firmware inside $SDK_DIR with:"
echo "  make dl_toolchain"
echo "  make k230_canmv_yahboom_adult_defconfig"
echo "  make -j\$(nproc)"
