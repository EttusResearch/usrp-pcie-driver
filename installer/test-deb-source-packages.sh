#!/bin/bash
set -euo pipefail

# Build and validate packages from generated source packages without installing:
#   RELEASES=jammy ./test-deb-source-packages.sh
#   RELEASES="jammy noble resolute" ./test-deb-source-packages.sh
#
# The source packages may be signed or unsigned; this test builds binary
# packages locally with unsigned output and never uploads or installs them.
# Keep extracted build trees for debugging when a test fails:
#   KEEP_BUILD_DIRS=1 RELEASES=jammy ./test-deb-source-packages.sh

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SOURCE_OUTPUT_DIR="${SOURCE_OUTPUT_DIR:-${SCRIPT_DIR}/out/source}"
TEST_OUTPUT_DIR="${TEST_OUTPUT_DIR:-${SCRIPT_DIR}/out/test-debs}"
RELEASES="${RELEASES:-jammy noble resolute}"
KEEP_BUILD_DIRS="${KEEP_BUILD_DIRS:-0}"
shopt -s nullglob

for tool in dpkg-buildpackage dpkg-deb dpkg-source find mktemp; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
        echo "Missing required tool: ${tool}" >&2
        exit 1
    fi
done

rm -rf "${TEST_OUTPUT_DIR}"
mkdir -p "${TEST_OUTPUT_DIR}"
WORK_DIR="$(mktemp -d "${TEST_OUTPUT_DIR}/build.XXXXXX")"
cleanup() {
    if [[ "${KEEP_BUILD_DIRS}" != 1 ]]; then
        rm -rf "${WORK_DIR}"
    fi
}
trap cleanup EXIT

for release in ${RELEASES}; do
    dsc_candidates=("${SOURCE_OUTPUT_DIR}/nib310rio_"*"~${release}1.dsc")
    if [[ "${#dsc_candidates[@]}" -ne 1 ]]; then
        echo "Missing source package for ${release} in ${SOURCE_OUTPUT_DIR}" >&2
        exit 1
    fi
    dsc="${dsc_candidates[0]}"

    extract_dir="${WORK_DIR}/nib310rio-${release}"
    dpkg-source -x "${dsc}" "${extract_dir}"

    (
        cd "${extract_dir}"
        dpkg-buildpackage -b -us -uc
    )

    for package in nib310rio-dkms nib310rio-dev; do
        deb_candidates=("${WORK_DIR}/${package}_"*"~${release}1_all.deb")
        if [[ "${#deb_candidates[@]}" -ne 1 ]]; then
            echo "Missing ${package} package for ${release}" >&2
            exit 1
        fi
        deb="${deb_candidates[0]}"

        package_version="$(dpkg-deb --field "${deb}" Version)"
        package_architecture="$(dpkg-deb --field "${deb}" Architecture)"
        [[ "${package_version}" == *"~${release}1" ]] || {
            echo "Unexpected version for ${deb}: ${package_version}" >&2
            exit 1
        }
        [[ "${package_architecture}" == all ]] || {
            echo "Unexpected architecture for ${deb}: ${package_architecture}" >&2
            exit 1
        }

        case "${package}" in
            nib310rio-dkms)
                expected_files=(
                    "usr/src/nib310rio-${package_version%%-*}/dkms.conf"
                    "usr/lib/udev/rules.d/99-nib310rio.rules"
                    "etc/modules-load.d/nib310rio.conf"
                )
                ;;
            nib310rio-dev)
                expected_files=("usr/include/nib310rio/nib310rio.h")
                ;;
        esac

        contents="$(dpkg-deb --contents "${deb}")"
        for expected_file in "${expected_files[@]}"; do
            grep -Fq "./${expected_file}" <<<"${contents}" || {
                echo "Missing ${expected_file} from ${deb}" >&2
                exit 1
            }
        done

        control_dir="${WORK_DIR}/control-${release}-${package}"
        rm -rf "${control_dir}"
        dpkg-deb --control "${deb}" "${control_dir}"
        for maintainer_script in postinst prerm; do
            if [[ -f "${control_dir}/${maintainer_script}" ]]; then
                sh -n "${control_dir}/${maintainer_script}"
            fi
        done

        cp "${deb}" "${TEST_OUTPUT_DIR}/"
        echo "Validated ${deb}"
    done

    if command -v lintian >/dev/null 2>&1; then
        lintian_debs=(
            "${WORK_DIR}/nib310rio-dkms_"*"~${release}1_all.deb"
            "${WORK_DIR}/nib310rio-dev_"*"~${release}1_all.deb"
        )
        lintian --display-info --pedantic \
            "${lintian_debs[@]}" || true
    fi
done

echo "Test packages are available in ${TEST_OUTPUT_DIR}"
