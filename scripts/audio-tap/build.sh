#!/usr/bin/env bash
# Build the listening-test firmware: the normal firmware plus the audio tap
# (scripts/audio-tap/audio_tap), which sends every dictation's audio and
# transcript to scripts/audio-tap/server.py on this computer.
#
#   scripts/audio-tap/build.sh                       # bring-up config into build-audiotap/
#   scripts/audio-tap/build.sh --variant hpf100      # label the clips this build records
#   scripts/audio-tap/build.sh --gain 36             # set the microphone gain (dB), main/ untouched
#   scripts/audio-tap/build.sh --ship                # shipping config (USB keyboard) into build-audiotap-ship/
#   scripts/audio-tap/build.sh --host 10.0.0.5       # the server's address, if the guess is wrong
#
# Then flash it:  BUILD_DIR=build-audiotap tools/flash.sh
#
# The bring-up config is the default because the board keeps its USB console:
# reflashing between listening tests needs no BOOT + PWR, and the log stays on
# one port. Typing then goes over Bluetooth only (sdkconfig.bringup).
#
# The server's address is compiled in. If this computer's IP changes, build
# again. It is passed to CMake on the command line and lands only in the
# (gitignored) build directory.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${HERE}/../.." && pwd)"

HOST=""
PORT=8765
VARIANT="baseline"
GAIN=""
SHIP=0

usage() { sed -n '2,/^set -euo/p' "${BASH_SOURCE[0]}" | sed '$d; s/^# \{0,1\}//'; exit "${1:-0}"; }

while [ $# -gt 0 ]; do
  case "$1" in
    --host)    HOST="${2:?}"; shift 2 ;;
    --port)    PORT="${2:?}"; shift 2 ;;
    --variant) VARIANT="${2:?}"; shift 2 ;;
    --gain)    GAIN="${2:?}"; shift 2 ;;
    --ship)    SHIP=1; shift ;;
    -h|--help) usage 0 ;;
    *) echo "unknown option: $1" >&2; usage 2 ;;
  esac
done

# Compiled into a C string literal: keep it to characters that need no escaping.
[[ "${VARIANT}" =~ ^[A-Za-z0-9._+-]{1,40}$ ]] || { echo "error: --variant takes 1-40 of A-Z a-z 0-9 . _ + -" >&2; exit 2; }
[[ "${PORT}" =~ ^[0-9]{1,5}$ ]] || { echo "error: --port takes a number" >&2; exit 2; }
if [ -n "${GAIN}" ]; then
  [[ "${GAIN}" =~ ^[0-9]{1,2}(\.[0-9])?$ ]] || { echo "error: --gain takes dB, e.g. 36 or 37.5" >&2; exit 2; }
fi

if [ -z "${HOST}" ]; then
  # The interface the default route leaves by is the one the board can reach,
  # unless that is a VPN tunnel: then the first Ethernet or Wi-Fi with an address.
  IFACE=$(route -n get default 2>/dev/null | awk '/interface:/ {print $2}' || true)
  case "${IFACE}" in utun*|ipsec*|ppp*|"") IFACE="" ;; esac
  [ -n "${IFACE}" ] && HOST=$(ipconfig getifaddr "${IFACE}" 2>/dev/null || true)
  if [ -z "${HOST}" ]; then
    for i in en0 en1 en2 en3 en4 en5 en6 en7 en8 en9; do
      HOST=$(ipconfig getifaddr "$i" 2>/dev/null || true)
      [ -n "${HOST}" ] && break
    done
  fi
  [ -n "${HOST}" ] || { echo "error: could not tell this computer's LAN address; pass --host" >&2; exit 1; }
fi
[[ "${HOST}" =~ ^[A-Za-z0-9.-]+$ ]] || { echo "error: --host takes an IPv4 address or a host name" >&2; exit 2; }

URL="http://${HOST}:${PORT}/api/clip"

if [ "${SHIP}" = 1 ]; then
  BUILD_DIR=build-audiotap-ship
  DEFAULTS="sdkconfig.defaults"
else
  BUILD_DIR=build-audiotap
  DEFAULTS="sdkconfig.defaults;sdkconfig.bringup"
fi

echo "audio tap: ${URL}  variant=${VARIANT}  gain=${GAIN:-as in main}  -> ${BUILD_DIR}/"

# Every -D is passed on every run, so dropping --gain really clears it from the CMake cache.
"${REPO_ROOT}/tools/idf.sh" -B "${BUILD_DIR}" \
  -DSDKCONFIG="${BUILD_DIR}/sdkconfig" \
  -DSDKCONFIG_DEFAULTS="${DEFAULTS}" \
  -DEXTRA_COMPONENT_DIRS=scripts/audio-tap/audio_tap \
  -DAUDIO_TAP_URL="${URL}" \
  -DAUDIO_TAP_VARIANT="${VARIANT}" \
  -DAUDIO_TAP_GAIN_DB="${GAIN}" \
  build

echo
echo "built ${BUILD_DIR}/. Next:"
echo "  python3 scripts/audio-tap/server.py              # leave it running"
echo "  BUILD_DIR=${BUILD_DIR} tools/flash.sh"
