#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
KERNEL_DIR="${PROJECT_ROOT}/kernel"
RULES_FILE="${PROJECT_ROOT}/scripts/99-nib310rio.rules"

MODULE_NAME="nib310rio"
DKMS_PACKAGE_NAME="nib310rio-dkms"
DEV_PACKAGE_NAME="nib310rio-dev"
PACKAGE_VERSION="${VERSION:-0.1.0}"
RPM_CHANGELOG_DATE="$(LC_ALL=C date '+%a %b %d %Y')"

OUTPUT_DIR="${SCRIPT_DIR}/out"

escape_sed_replacement() {
    printf '%s' "$1" | sed -e 's/[\\&|]/\\&/g'
}

render_template() {
    local template="$1"
    local destination="$2"
    local package_name="${3:-${DKMS_PACKAGE_NAME}}"
    local module_name_escaped
    local package_name_escaped
    local package_version_escaped
    local rpm_changelog_date_escaped

    module_name_escaped="$(escape_sed_replacement "${MODULE_NAME}")"
    package_name_escaped="$(escape_sed_replacement "${package_name}")"
    package_version_escaped="$(escape_sed_replacement "${PACKAGE_VERSION}")"
    rpm_changelog_date_escaped="$(escape_sed_replacement "${RPM_CHANGELOG_DATE}")"

    sed \
        -e "s|@MODULE_NAME@|${module_name_escaped}|g" \
        -e "s|@PACKAGE_NAME@|${package_name_escaped}|g" \
        -e "s|@VERSION@|${package_version_escaped}|g" \
        -e "s|@RPM_CHANGELOG_DATE@|${rpm_changelog_date_escaped}|g" \
        "$template" > "$destination"

    printf '\n' >> "$destination"
}

copy_module_source() {
    local destination="$1"

    mkdir -p "${destination}/kernel"

    while IFS= read -r -d '' file; do
        cp "$file" "${destination}/kernel/"
    done < <(find "${KERNEL_DIR}" -maxdepth 1 -type f \( \( -name '*.c' ! -name '*.mod.c' \) -o -name '*.h' -o -name 'Makefile' -o -name 'Kbuild' \) -print0)
}

prepare_usr_src_tree() {
    local destination="$1"
    local src_root="${destination}/usr/src/${MODULE_NAME}-${PACKAGE_VERSION}"

    mkdir -p "$src_root"
    copy_module_source "$src_root"
    render_template "${SCRIPT_DIR}/dkms.conf.in" "${src_root}/dkms.conf"
}

write_modules_load_file() {
    local destination="$1"

    mkdir -p "${destination}/etc/modules-load.d"
    printf '%s\n' "${MODULE_NAME}" > "${destination}/etc/modules-load.d/${MODULE_NAME}.conf"
}

copy_udev_rule() {
    local destination="$1"

    mkdir -p "${destination}/usr/lib/udev/rules.d"
    cp "${RULES_FILE}" "${destination}/usr/lib/udev/rules.d/99-${MODULE_NAME}.rules"
}

install_dev_header() {
    local destination="$1"

    mkdir -p "${destination}/usr/include/${MODULE_NAME}"
    cp "${KERNEL_DIR}/${MODULE_NAME}.h" "${destination}/usr/include/${MODULE_NAME}/${MODULE_NAME}.h"
}

warn_missing_tool() {
    local tool_name="$1"

    if ! command -v "$tool_name" >/dev/null 2>&1; then
        echo "Missing required tool: ${tool_name}" >&2
        return 1
    fi
}
