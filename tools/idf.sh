#!/usr/bin/env bash
# Run idf.py inside the pinned ESP-IDF container.
#
#   tools/idf.sh build
#   tools/idf.sh size
#   tools/idf.sh menuconfig
#
# Flashing is NOT possible through this script: Docker Desktop on macOS cannot
# pass a USB serial device into the container. Build here, flash with
# tools/flash.sh on the host.
set -euo pipefail

IMAGE="espressif/idf:v6.1.1"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# The component manager (2.5 and later) keeps IDF's own root-level
# dependencies under $IDF_TOOLS_PATH, /opt/esp in the image, which only root
# can write. We run as the calling user so build output stays theirs, so give
# it a writable scratch directory there.
ROOT_COMPONENTS=(--tmpfs "/opt/esp/root_managed_components:rw,uid=$(id -u),gid=$(id -g),mode=0755")

case "${1:-}" in
  flash|monitor|erase-flash|erase_flash)
    echo "error: '$1' needs the USB device, which Docker on macOS cannot see." >&2
    echo "       Build with 'tools/idf.sh build', then run 'tools/flash.sh'." >&2
    exit 2
    ;;
esac

# The settings page, main/settings_page.html, which main/CMakeLists.txt embeds, is built from frontend/ by Bun,
# here on the host: the container has no Bun, and the built file is not in git. Before every build (build, all,
# app), and before anything else that configures (menuconfig, reconfigure, ...) when there is none yet. An option's
# value is not a command (`-B build size`). `bun install` first, which takes a moment only when frontend/bun.lock has
# changed; the page is rewritten only when it changes, so an unchanged one relinks nothing.
need_page=0
skip=0
for arg in "$@"; do
  if [ "${skip}" = 1 ]; then
    skip=0
    continue
  fi
  case "${arg}" in
    -B|-C|-D|-G|-p|-b|--build-dir|--project-dir|--generator|--port|--baud) skip=1 ;;
    build|all|app) need_page=1 ;;
  esac
done
[ -f "${REPO_ROOT}/main/settings_page.html" ] || need_page=1
if [ "${need_page}" = 1 ]; then
  command -v bun >/dev/null 2>&1 || {
    echo "error: the settings page (frontend/) is built with Bun, which is not installed: https://bun.sh" >&2
    exit 1
  }
  (cd "${REPO_ROOT}/frontend" && bun install --frozen-lockfile --silent && bun run --silent build) || {
    echo "error: the settings page (frontend/) did not build" >&2
    exit 1
  }
fi

# The version stamp (CMakeLists.txt): the commit, plus -dirty for uncommitted
# changes. Read here, on every run, and handed to CMake, for two reasons. CMake
# reads git only when it configures, so an incremental build would keep the
# commit the build directory was made at; a changed -D makes idf.py configure
# again. And in a git worktree the container cannot read git at all: the
# worktree's .git is a link to a directory that is not mounted.
GIT_REV=()
if rev=$(git -C "${REPO_ROOT}" rev-parse --short=7 HEAD 2>/dev/null); then
  if [ -n "$(git -C "${REPO_ROOT}" status --porcelain --untracked-files=no 2>/dev/null)" ]; then
    rev="${rev}-dirty"
  fi
  GIT_REV=("-DVOCAKEY_GIT_REV=${rev}")
fi

# ${a[@]+...}: an empty array is an error under `set -u` in macOS's bash 3.2.
exec docker run --rm -t \
  -v "${REPO_ROOT}:/project" \
  -w /project \
  -u "$(id -u):$(id -g)" \
  -e HOME=/tmp \
  "${ROOT_COMPONENTS[@]}" \
  "${IMAGE}" \
  idf.py ${GIT_REV[@]+"${GIT_REV[@]}"} "$@"
