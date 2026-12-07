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
# shows up: this board has NO RESET button — CHIP_PU is driven by the AXP2101 —
# and while VocaKey runs, BOOT is Talk and a tap of PWR is Undo. To force the
# ROM bootloader: switch it off (hold PWR until the screen goes dark), then
# hold BOOT, tap PWR (or unplug/replug USB-C), release BOOT.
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
# tools/update_mode.py needs pyserial, which esptool has: so the Python esptool.py runs with (a pipx or uv install:
# its first line, or for a long path pip's /bin/sh wrapper, whose second line names it), else python3. The first of
# those that has it.
candidates=()
if esptool_path=$(command -v esptool.py 2>/dev/null); then
  shebang=$(head -1 "${esptool_path}" | tr -d '\r')
  case "${shebang}" in
    '#!/usr/bin/env '*) candidates+=("${shebang#\#!/usr/bin/env }") ;;
    '#!/bin/sh'*) candidates+=("$(sed -n "2s/^'''exec' \"\([^\"]*\)\".*/\1/p" "${esptool_path}")") ;;
    '#!'*) candidates+=("${shebang#\#!}") ;;
  esac
fi
candidates+=(python3)
PY=
for c in "${candidates[@]}"; do
  if [ -n "${c}" ] && "${c}" -c 'import serial' >/dev/null 2>&1; then PY=${c}; break; fi
done

for f in bootloader/bootloader.bin partition_table/partition-table.bin ota_data_initial.bin vocakey.bin; do
  [ -f "${BUILD}/${f}" ] || { echo "error: ${BUILD}/${f} missing. Run tools/idf.sh build first." >&2; exit 1; }
done

PORT="${1:-}"
if [ -z "${PORT}" ]; then
  [ -n "${PY}" ] || {
    echo "error: no Python with pyserial to find the board (python3 -m pip install --user pyserial), or name the" >&2
    echo "       port: tools/flash.sh /dev/cu.usbmodem..." >&2
    exit 1
  }
  PORT=$("${PY}" "${REPO_ROOT}/tools/update_mode.py") || exit 1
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
