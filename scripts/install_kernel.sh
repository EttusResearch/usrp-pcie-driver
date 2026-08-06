#!/bin/bash
# Install or uninstall the NIB310RIO kernel driver

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
KERNEL_DIR="${SCRIPT_DIR}/../kernel"
MODULE_NAME="nib310rio"
MODULE_FILE="${KERNEL_DIR}/${MODULE_NAME}.ko"
KERNEL_VERSION=$(uname -r)
MODULE_DEST="/lib/modules/${KERNEL_VERSION}/extra"
MODLOAD_CONF="/etc/modules-load.d/${MODULE_NAME}.conf"

show_usage() {
    echo "Usage: sudo $0 [install|uninstall]"
    echo ""
    echo "  install     - Install module to system, enable auto-load on boot, and load now (default)"
    echo "  uninstall   - Unload module, remove from system, and disable auto-load"
    echo ""
    echo "If no argument is provided, the script will install the module."
}

check_root() {
    if [ "$EUID" -ne 0 ]; then
        echo "Error: This script must be run as root or with sudo"
        return 1
    fi
    return 0
}

is_module_loaded() {
    lsmod | grep -q "^${MODULE_NAME}\s"
}

is_module_installed() {
    [ -f "${MODULE_DEST}/${MODULE_NAME}.ko" ]
}

is_autoload_configured() {
    [ -f "${MODLOAD_CONF}" ]
}

install_module() {
    if [ ! -f "${MODULE_FILE}" ]; then
        echo "Error: Module file not found at ${MODULE_FILE}"
        return 1
    fi

    # Create destination directory if it doesn't exist
    echo "Creating module directory ${MODULE_DEST}..."
    mkdir -p "${MODULE_DEST}"

    # Copy module to system location
    echo "Installing kernel module to ${MODULE_DEST}..."
    cp "${MODULE_FILE}" "${MODULE_DEST}/"

    if [ $? -ne 0 ]; then
        echo "Error: Failed to copy module file."
        return 1
    fi

    # Update module dependencies
    echo "Updating module dependencies..."
    depmod -a

    # Configure auto-load on boot
    echo "Configuring module to load on boot..."
    echo "${MODULE_NAME}" > "${MODLOAD_CONF}"

    # Load the module now
    if is_module_loaded; then
        echo "Module ${MODULE_NAME} is already loaded."
    else
        echo "Loading kernel module ${MODULE_NAME}..."
        modprobe "${MODULE_NAME}"

        if [ $? -eq 0 ]; then
            echo "Module ${MODULE_NAME} loaded successfully."
        else
            echo "Error: Failed to load module ${MODULE_NAME}."
            return 1
        fi
    fi

    echo ""
    echo "Module installed to system"
    echo "Module configured to load automatically on boot"
    echo "Module loaded and ready to use"
    echo ""
    echo "Device nodes should be created automatically with proper permissions (if udev rules are installed)."
}

uninstall_module() {
    local removed_something=false

    # Remove auto-load configuration
    if is_autoload_configured; then
        echo "Removing auto-load configuration..."
        rm -f "${MODLOAD_CONF}"
        removed_something=true
    fi

    # Unload module if loaded
    if is_module_loaded; then
        echo "Unloading kernel module ${MODULE_NAME}..."
        modprobe -r "${MODULE_NAME}"

        if [ $? -eq 0 ]; then
            echo "Module ${MODULE_NAME} unloaded successfully."
            removed_something=true
        else
            echo "Error: Failed to unload module ${MODULE_NAME}."
            return 1
        fi
    fi

    # Remove installed module
    if is_module_installed; then
        echo "Removing kernel module from ${MODULE_DEST}..."
        rm -f "${MODULE_DEST}/${MODULE_NAME}.ko"

        # Update module dependencies
        echo "Updating module dependencies..."
        depmod -a
        removed_something=true
    fi

    if [ "$removed_something" = true ]; then
        echo ""
        echo "Module unloaded"
        echo "Module removed from system"
        echo "Auto-load configuration removed"
    else
        echo "Module was not installed or loaded."
    fi
}

# Check root privileges first
if ! check_root; then
    return 1 2>/dev/null || exit 1
fi

# Main script logic
case "${1:-install}" in
    install)
        install_module
        ;;
    uninstall)
        uninstall_module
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
