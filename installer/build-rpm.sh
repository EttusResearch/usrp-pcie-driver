#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source "${SCRIPT_DIR}/common.sh"

BUILD_ROOT="${OUTPUT_DIR}/rpm"
RPMROOT="${BUILD_ROOT}/rpmbuild"
SOURCES_DIR="${RPMROOT}/SOURCES"
SPECS_DIR="${RPMROOT}/SPECS"
PAYLOAD_DIR="${BUILD_ROOT}/${PACKAGE_NAME}-${PACKAGE_VERSION}"
TARBALL="${SOURCES_DIR}/${PACKAGE_NAME}-${PACKAGE_VERSION}.tar.gz"
SPEC_FILE="${SPECS_DIR}/${PACKAGE_NAME}.spec"

rm -rf "${BUILD_ROOT}"
mkdir -p "${SOURCES_DIR}" "${SPECS_DIR}" "${RPMROOT}/BUILD" "${RPMROOT}/BUILDROOT" "${RPMROOT}/RPMS" "${RPMROOT}/SRPMS"

prepare_usr_src_tree "${PAYLOAD_DIR}"
copy_udev_rule "${PAYLOAD_DIR}"
write_modules_load_file "${PAYLOAD_DIR}"
install_dev_header "${PAYLOAD_DIR}"

tar -C "${BUILD_ROOT}" -czf "${TARBALL}" "${PACKAGE_NAME}-${PACKAGE_VERSION}"
render_template "${SCRIPT_DIR}/rpm/${PACKAGE_NAME}.spec.in" "${SPEC_FILE}"

if command -v rpmbuild >/dev/null 2>&1; then
    rpmbuild --define "_topdir ${RPMROOT}" -ba "${SPEC_FILE}"
    echo "Built RPM artifacts under ${RPMROOT}/RPMS and ${RPMROOT}/SRPMS"
else
    echo "rpmbuild is not installed; generated spec and source tarball only."
    echo "Spec: ${SPEC_FILE}"
    echo "Source tarball: ${TARBALL}"
fi
