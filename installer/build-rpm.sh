#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/common.sh"

BUILD_ROOT="${OUTPUT_DIR}/rpm"
RPMROOT="${BUILD_ROOT}/rpmbuild"
SOURCES_DIR="${RPMROOT}/SOURCES"
SPECS_DIR="${RPMROOT}/SPECS"
DKMS_PAYLOAD_DIR="${BUILD_ROOT}/${DKMS_PACKAGE_NAME}-${PACKAGE_VERSION}"
DKMS_TARBALL="${SOURCES_DIR}/${DKMS_PACKAGE_NAME}-${PACKAGE_VERSION}.tar.gz"
DKMS_SPEC_FILE="${SPECS_DIR}/${DKMS_PACKAGE_NAME}.spec"

DEV_PAYLOAD_DIR="${BUILD_ROOT}/${DEV_PACKAGE_NAME}-${PACKAGE_VERSION}"
DEV_TARBALL="${SOURCES_DIR}/${DEV_PACKAGE_NAME}-${PACKAGE_VERSION}.tar.gz"
DEV_SPEC_FILE="${SPECS_DIR}/${DEV_PACKAGE_NAME}.spec"

rm -rf "${BUILD_ROOT}"
mkdir -p "${SOURCES_DIR}" "${SPECS_DIR}" "${RPMROOT}/BUILD" "${RPMROOT}/BUILDROOT" "${RPMROOT}/RPMS" "${RPMROOT}/SRPMS"

prepare_usr_src_tree "${DKMS_PAYLOAD_DIR}"
copy_udev_rule "${DKMS_PAYLOAD_DIR}"
write_modules_load_file "${DKMS_PAYLOAD_DIR}"

mkdir -p "${DEV_PAYLOAD_DIR}"
install_dev_header "${DEV_PAYLOAD_DIR}"

tar -C "${BUILD_ROOT}" -czf "${DKMS_TARBALL}" "${DKMS_PACKAGE_NAME}-${PACKAGE_VERSION}"
tar -C "${BUILD_ROOT}" -czf "${DEV_TARBALL}" "${DEV_PACKAGE_NAME}-${PACKAGE_VERSION}"

render_template "${SCRIPT_DIR}/rpm/${DKMS_PACKAGE_NAME}.spec.in" "${DKMS_SPEC_FILE}" "${DKMS_PACKAGE_NAME}"
render_template "${SCRIPT_DIR}/rpm/${DEV_PACKAGE_NAME}.spec.in" "${DEV_SPEC_FILE}" "${DEV_PACKAGE_NAME}"

if command -v rpmbuild >/dev/null 2>&1; then
    rpmbuild --define "_topdir ${RPMROOT}" -ba "${DKMS_SPEC_FILE}"
    rpmbuild --define "_topdir ${RPMROOT}" -ba "${DEV_SPEC_FILE}"
    echo "Built RPM artifacts under ${RPMROOT}/RPMS and ${RPMROOT}/SRPMS"
else
    echo "rpmbuild is not installed; generated spec and source tarball only."
    echo "Spec: ${DKMS_SPEC_FILE}"
    echo "Source tarball: ${DKMS_TARBALL}"
    echo "Spec: ${DEV_SPEC_FILE}"
    echo "Source tarball: ${DEV_TARBALL}"
fi
