#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/common.sh"

warn_missing_tool dpkg-deb

BUILD_ROOT="${OUTPUT_DIR}/deb"
DKMS_PKG_ROOT="${BUILD_ROOT}/pkgroot-${DKMS_PACKAGE_NAME}"
DKMS_DEBIAN_DIR="${DKMS_PKG_ROOT}/DEBIAN"
DKMS_PACKAGE_FILE="${BUILD_ROOT}/${DKMS_PACKAGE_NAME}_${PACKAGE_VERSION}_all.deb"

DEV_PKG_ROOT="${BUILD_ROOT}/pkgroot-${DEV_PACKAGE_NAME}"
DEV_DEBIAN_DIR="${DEV_PKG_ROOT}/DEBIAN"
DEV_PACKAGE_FILE="${BUILD_ROOT}/${DEV_PACKAGE_NAME}_${PACKAGE_VERSION}_all.deb"

rm -rf "${BUILD_ROOT}"
mkdir -p "${DKMS_DEBIAN_DIR}" "${DEV_DEBIAN_DIR}"

prepare_usr_src_tree "${DKMS_PKG_ROOT}"
copy_udev_rule "${DKMS_PKG_ROOT}"
write_modules_load_file "${DKMS_PKG_ROOT}"

render_template "${SCRIPT_DIR}/debian/control.in" "${DKMS_DEBIAN_DIR}/control" "${DKMS_PACKAGE_NAME}"
render_template "${SCRIPT_DIR}/debian/postinst.in" "${DKMS_DEBIAN_DIR}/postinst" "${DKMS_PACKAGE_NAME}"
render_template "${SCRIPT_DIR}/debian/prerm.in" "${DKMS_DEBIAN_DIR}/prerm" "${DKMS_PACKAGE_NAME}"

chmod 0755 "${DKMS_DEBIAN_DIR}/postinst" "${DKMS_DEBIAN_DIR}/prerm"

install_dev_header "${DEV_PKG_ROOT}"
render_template "${SCRIPT_DIR}/debian/control-dev.in" "${DEV_DEBIAN_DIR}/control" "${DEV_PACKAGE_NAME}"
render_template "${SCRIPT_DIR}/debian/postinst-dev.in" "${DEV_DEBIAN_DIR}/postinst" "${DEV_PACKAGE_NAME}"

chmod 0755 "${DEV_DEBIAN_DIR}/postinst"

dpkg-deb --root-owner-group --build "${DKMS_PKG_ROOT}" "${DKMS_PACKAGE_FILE}"
dpkg-deb --root-owner-group --build "${DEV_PKG_ROOT}" "${DEV_PACKAGE_FILE}"

echo "Built Debian package: ${DKMS_PACKAGE_FILE}"
echo "Built Debian package: ${DEV_PACKAGE_FILE}"
