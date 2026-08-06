#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/common.sh"

warn_missing_tool dpkg-deb

BUILD_ROOT="${OUTPUT_DIR}/deb"
PKG_ROOT="${BUILD_ROOT}/pkgroot"
DEBIAN_DIR="${PKG_ROOT}/DEBIAN"
PACKAGE_FILE="${BUILD_ROOT}/${PACKAGE_NAME}_${PACKAGE_VERSION}_all.deb"

rm -rf "${BUILD_ROOT}"
mkdir -p "${DEBIAN_DIR}"

prepare_usr_src_tree "${PKG_ROOT}"
copy_udev_rule "${PKG_ROOT}"
write_modules_load_file "${PKG_ROOT}"
install_dev_header "${PKG_ROOT}"

render_template "${SCRIPT_DIR}/debian/control.in" "${DEBIAN_DIR}/control"
render_template "${SCRIPT_DIR}/debian/postinst.in" "${DEBIAN_DIR}/postinst"
render_template "${SCRIPT_DIR}/debian/prerm.in" "${DEBIAN_DIR}/prerm"

chmod 0755 "${DEBIAN_DIR}/postinst" "${DEBIAN_DIR}/prerm"

dpkg-deb --root-owner-group --build "${PKG_ROOT}" "${PACKAGE_FILE}"

echo "Built Debian package: ${PACKAGE_FILE}"
