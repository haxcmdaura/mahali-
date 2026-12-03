#!/usr/bin/env bash
# Build a self-contained Mahali AppImage.
#
# linuxdeploy + linuxdeploy-plugin-qt copy the Qt libraries, platform plugins,
# SQL driver and Qt resources into the AppDir. The result runs on a Linux
# machine without Qt installed, unlike the .deb which deliberately depends on
# the distribution's Qt packages.
#
# Requirements:
#   - cmake, a C++17 compiler, Qt 6 development packages
#   - linuxdeploy and linuxdeploy-plugin-qt on PATH (or set LINUXDEPLOY)
#
# Usage:
#   ./packaging/linux/build-appimage.sh
#   QMAKE=$HOME/Qt/6.7.2/gcc_64/bin/qmake ./packaging/linux/build-appimage.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${ROOT}/build-release}"
APPDIR="${APPDIR:-${ROOT}/build-appimage/AppDir}"
JOBS="${JOBS:-$(nproc)}"

LINUXDEPLOY="${LINUXDEPLOY:-$(command -v linuxdeploy || true)}"
if [[ -z "${LINUXDEPLOY}" || ! -x "${LINUXDEPLOY}" ]]; then
    cat >&2 <<'EOF'
error: linuxdeploy was not found.

Download the continuous build from:
  https://github.com/linuxdeploy/linuxdeploy/releases
and the Qt plugin from:
  https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases

Put both executables on PATH, or run:
  LINUXDEPLOY=/path/to/linuxdeploy ./packaging/linux/build-appimage.sh
EOF
    exit 1
fi

if [[ -z "${QMAKE:-}" ]]; then
    QMAKE="$(command -v qmake6 || command -v qmake || true)"
fi
if [[ -z "${QMAKE}" || ! -x "${QMAKE}" ]]; then
    echo "error: qmake6/qmake was not found; set QMAKE to the Qt 6 qmake binary." >&2
    exit 1
fi

# The Qt plugin looks for its companion plugin next to linuxdeploy.
export PATH="$(dirname "${LINUXDEPLOY}"):${PATH}"
export QMAKE

echo "==> Building Mahali (Release)"
cmake -S "${ROOT}" -B "${BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "${BUILD_DIR}" --parallel "${JOBS}"

echo "==> Staging install tree"
rm -rf "${APPDIR}"
DESTDIR="${APPDIR}" cmake --install "${BUILD_DIR}"

echo "==> Deploying Qt and producing the AppImage"
"${LINUXDEPLOY}" \
    --appdir "${APPDIR}" \
    --plugin qt \
    --output appimage

echo "==> Done. The AppImage is in ${ROOT} (or the current directory)."
