#!/bin/bash
# Install or uninstall udev rules for NIB310RIO devices

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
RULES_FILE="99-nib310rio.rules"
SOURCE_FILE="${SCRIPT_DIR}/${RULES_FILE}"
DEST_DIR="/etc/udev/rules.d"
DEST_FILE="${DEST_DIR}/${RULES_FILE}"

show_usage() {
    echo "Usage: sudo $0 [install|uninstall]"
    echo ""
    echo "  install     - Install udev rules for NIB310RIO devices (default)"
    echo "  uninstall   - Remove udev rules for NIB310RIO devices"
    echo ""
    echo "If no argument is provided, the script will install the rules if not already installed."
}

check_root() {
    if [ "$EUID" -ne 0 ]; then
        echo "Error: This script must be run as root or with sudo"
        return 1
    fi
    return 0
}

is_installed() {
    [ -f "${DEST_FILE}" ]
}

install_rules() {
    if is_installed; then
        echo "udev rules are already installed at ${DEST_FILE}."
        return 0
    fi

    if [ ! -f "${SOURCE_FILE}" ]; then
        echo "Error: Rules file not found at ${SOURCE_FILE}"
        return 1
    fi

    echo "Installing udev rules to ${DEST_FILE}..."
    cp "${SOURCE_FILE}" "${DEST_FILE}"

    if [ $? -eq 0 ]; then
        echo "Reloading udev rules..."
        udevadm control --reload-rules
        udevadm trigger
        echo "Done! Device permissions will be automatically set when the kernel module is loaded."
    else
        echo "Error: Failed to install udev rules."
        return 1
    fi
}

uninstall_rules() {
    if ! is_installed; then
        echo "udev rules are not installed at ${DEST_FILE}."
        echo "Nothing to uninstall."
        return 0
    fi

    echo "Removing udev rules from ${DEST_FILE}..."
    rm "${DEST_FILE}"

    if [ $? -eq 0 ]; then
        echo "Reloading udev rules..."
        udevadm control --reload-rules
        udevadm trigger
        echo "Done! udev rules have been removed."
        echo "Note: You may need to manually set permissions on /dev/nib310rio* devices after reloading the kernel module."
    else
        echo "Error: Failed to remove udev rules."
        return 1
    fi
}

# Check root privileges first
if ! check_root; then
    return 1 2>/dev/null || exit 1
fi

# Main script logic
case "${1:-install}" in
    install)
        install_rules
        ;;
    uninstall)
        uninstall_rules
        ;;
    -h|--help)
        show_usage
        exit 0
        ;;
    *)
        echo "Error: Invalid argument '${1}'"
        echo ""
        show_usage
        exit 1
        ;;
esac
