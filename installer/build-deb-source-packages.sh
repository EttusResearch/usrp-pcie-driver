#!/bin/bash
set -euo pipefail

# Build signed source packages for all supported releases (default):
#   VERSION=0.1.0 ./build-deb-source-packages.sh
#
# Build signed source packages for one release:
#   RELEASES=jammy VERSION=0.1.0 ./build-deb-source-packages.sh
#
# Build unsigned packages locally from a dirty checkout for testing only:
#   ALLOW_DIRTY=1 UNSIGNED=1 RELEASES=jammy VERSION=0.1.0 \
#       ./build-deb-source-packages.sh
#
# Build unsigned packages for all releases locally:
#   ALLOW_DIRTY=1 UNSIGNED=1 VERSION=0.1.0 ./build-deb-source-packages.sh
#
# Upload the signed source packages after building (prompts for confirmation):
#   UPLOAD=1 VERSION=0.1.0 ./build-deb-source-packages.sh
#
# Upload without the confirmation prompt, for controlled automation only:
#   UPLOAD=1 FORCE_YES=1 VERSION=0.1.0 ./build-deb-source-packages.sh

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
OUTPUT_DIR="${OUTPUT_DIR:-${SCRIPT_DIR}/out/source}"
VERSION="${VERSION:-0.1.0}"
RELEASES="${RELEASES:-jammy noble resolute}"
MAINTAINER="${DEBEMAIL:-Ettus Research <uhd.maintainer@emerson.com>}"
ALLOW_DIRTY="${ALLOW_DIRTY:-0}"
UNSIGNED="${UNSIGNED:-0}"
UPLOAD="${UPLOAD:-0}"
FORCE_YES="${FORCE_YES:-0}"
PPA="ppa:ettusresearch/uhd"

if [[ "${UPLOAD}" == 1 && "${UNSIGNED}" == 1 ]]; then
    echo "Cannot upload unsigned source packages." >&2
    exit 1
fi

if [[ "${UPLOAD}" == 1 && "${ALLOW_DIRTY}" == 1 ]]; then
    echo "Cannot upload packages built with ALLOW_DIRTY=1." >&2
    exit 1
fi

for tool in debuild dpkg-parsechangelog git rsync tar; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
        echo "Missing required tool: ${tool}" >&2
        exit 1
    fi
done

if [[ -n "$(git -C "${PROJECT_ROOT}" status --porcelain --untracked-files=all)" ]]; then
    if [[ "${ALLOW_DIRTY}" != 1 ]]; then
        echo "This script requires a clean repository." >&2
        echo "Set ALLOW_DIRTY=1 only for local build testing." >&2
        exit 1
    fi
    echo "Warning: building from a dirty repository for local testing." >&2
fi

rm -rf "${OUTPUT_DIR}"
mkdir -p "${OUTPUT_DIR}"

SOURCE_DIR="${OUTPUT_DIR}/nib310rio-${VERSION}"
rsync -a \
    --exclude='.git' \
    --exclude='.ci' \
    --exclude='installer/out' \
    --exclude='build' \
    --exclude='*.swp' \
    "${PROJECT_ROOT}/" "${SOURCE_DIR}/"

tar -cJf "${OUTPUT_DIR}/nib310rio_${VERSION}.orig.tar.xz" \
    -C "${SOURCE_DIR}" --exclude=./debian .

for release in ${RELEASES}; do
    BUILD_DIR="${OUTPUT_DIR}/build-${release}"
    rm -rf "${BUILD_DIR}"
    cp -a "${SOURCE_DIR}" "${BUILD_DIR}"
    cp -a "${SCRIPT_DIR}/debian-source" "${BUILD_DIR}/debian"
    chmod 0755 "${BUILD_DIR}/debian/rules"

    sed \
        -e "s|@VERSION@|${VERSION}|g" \
        -e "s|@RELEASE@|${release}|g" \
        -e "s|@MAINTAINER@|${MAINTAINER}|g" \
        -e "s|@CHANGELOG_DATE@|$(LC_ALL=C date -R)|g" \
        "${BUILD_DIR}/debian/changelog.in" > "${BUILD_DIR}/debian/changelog"
    rm -f "${BUILD_DIR}/debian/changelog.in"

    (
        cd "${BUILD_DIR}"
        debuild_options=(-S -i -sa)
        if [[ "${UNSIGNED}" == 1 ]]; then
            debuild_options+=(-us -uc)
        fi
        debuild "${debuild_options[@]}"
    )
done

echo "Source packages are available in ${OUTPUT_DIR}"

if [[ "${UPLOAD}" == 1 ]]; then
    if ! command -v dput >/dev/null 2>&1; then
        echo "Missing required tool: dput" >&2
        exit 1
    fi

    if [[ "${FORCE_YES}" != 1 ]]; then
        echo "Upload source packages to ${PPA}? (yes/no)"
        read -r response
        if [[ "${response}" != yes ]]; then
            echo "Upload cancelled."
            exit 0
        fi
    fi

    for release in ${RELEASES}; do
        changes_file="${OUTPUT_DIR}/nib310rio_${VERSION}-0ubuntu1~${release}1_source.changes"
        dput "${PPA}" "${changes_file}"
    done
fi
