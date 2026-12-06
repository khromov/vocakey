#!/usr/bin/env bash
# Flash the container-built binaries from the host, because Docker on macOS
# cannot reach the USB serial port.
#
# Prerequisite (once):   python3 -m pip install --user esptool esp-idf-monitor
#
#   tools/flash.sh                 # auto-detect the port
#   tools/flash.sh /dev/cu.usbmodem101
#
# Without a port, tools/update_mode.py finds the board by its USB id. A
# bring-up build (or the bootloader itself) is flashed as it is. A shipping
# build is asked to restart into its bootloader: the device asks on its screen,
# and a tap on Restart lets the flash go on (main/ui/ui_update.h). If neither
# shows up: this board has NO RESET button — CHIP_PU is driven by the AXP2101.
# To force the ROM bootloader: hold BOOT, tap PWR (or unplug/replug USB-C),
# release BOOT.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# BUILD_DIR picks another build directory, e.g. the bring-up build's (sdkconfig.bringup).
BUILD="${BUILD_DIR:-build}"
[ "${BUILD#/}" != "${BUILD}" ] || BUILD="${REPO_ROOT}/${BUILD}"

command -v esptool.py >/dev/null 2>&1 || python3 -m esptool version >/dev/null 2>&1 || {
  echo "error: esptool not found. Run: python3 -m pip install --user esptool" >&2
  exit 1
}
ESPTOOL=$(command -v esptool.py >/dev/null 2>&1 && echo "esptool.py" || echo "python3 -m esptool")
# The Python that has esptool has pyserial too: esptool.py's own (a pipx or uv install), or python3.
PY=python3
if command -v esptool.py >/dev/null 2>&1; then
  shebang=$(head -1 "$(command -v esptool.py)")
  case "${shebang}" in '#!'*python*) PY=${shebang#\#!} ;; esac
fi

for f in bootloader/bootloader.bin partition_table/partition-table.bin ota_data_initial.bin vocakey.bin; do
  [ -f "${BUILD}/${f}" ] || { echo "error: ${BUILD}/${f} missing. Run tools/idf.sh build first." >&2; exit 1; }
done

PORT="${1:-}"
if [ -z "${PORT}" ]; then
  PORT=$(${PY} "${REPO_ROOT}/tools/update_mode.py") || exit 1
fi
echo "flashing via ${PORT}"

# --after watchdog-reset re-samples the strapping pins. A plain USB-Serial-JTAG
# reset is only a core reset, which can leave the chip stuck in download mode.
${ESPTOOL} --chip esp32s3 --port "${PORT}" --baud 921600 \
  --before default-reset --after watchdog-reset \
  write-flash -z \
  --flash-mode dio --flash-freq 80m --flash-size 16MB \
  0x0     "${BUILD}/bootloader/bootloader.bin" \
  0x8000  "${BUILD}/partition_table/partition-table.bin" \
  0xf000  "${BUILD}/ota_data_initial.bin" \
  0x20000 "${BUILD}/vocakey.bin"

echo
echo "flashed. monitor with:  python3 -m esp_idf_monitor --port ${PORT}"
