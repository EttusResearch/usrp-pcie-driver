# nib310rio

Linux kernel driver repository for the NI-B310 RIO (`nib310rio`) stack.

This repository has been intentionally slimmed down to the core components needed
to build, install, package, and manage the driver:

- `kernel/`: Out-of-tree Linux kernel module source (`nib310rio`)
- `installer/`: DKMS-based Debian/RPM package build tooling
- `scripts/`: Host-side install/uninstall helpers for module and udev rules

## Repository Layout

### `kernel/`

Contains the kernel module source and Makefile.

- `nib310rio.c`, `nib310rio.h`: Driver implementation and headers
- `Makefile`: Standard out-of-tree kernel module build entry points

Supported make targets:

```sh
cd kernel
make        # Build nib310rio.ko for the running kernel
make clean  # Clean module build artifacts
```

## `installer/`

Contains packaging infrastructure for source-based DKMS delivery and a
separate development header package.

- `build-deb.sh`: Build Debian packages (`nib310rio-dkms` and `nib310rio-dev`)
- `build-rpm.sh`: Build RPM packages (`nib310rio-dkms` and `nib310rio-dev`)
- `clean.sh`: Remove packaging/build artifacts

Installed packages are split by responsibility:

- `nib310rio-dkms`: Places driver source under `/usr/src/nib310rio-<version>/`
  and manages DKMS module build/install. Packaged udev rules are installed
  under `/usr/lib/udev/rules.d/`.
- `nib310rio-dev`: Installs userspace header
  `/usr/include/nib310rio/nib310rio.h`.

See `installer/README.md` for packaging details.

## `scripts/`

Operational scripts for direct system installation and local development:

- `install_kernel.sh`: Install/uninstall the built module on a host
- `install_udev_rules.sh`: Install/uninstall udev rules
- `99-nib310rio.rules`: udev permissions for device nodes

The direct helper installs the local udev override under
`/etc/udev/rules.d/`; Debian and RPM packages install the package-owned rule
under `/usr/lib/udev/rules.d/`.

## Prerequisites

For local build/install workflows:

- Linux kernel headers for the running kernel
- Build tools: `make`, `gcc`
- Root access (`sudo`) for host install/uninstall operations

For package-based workflows:

- `dkms`
- `pahole` (optional on many systems; required when selected `dkms` packaging or kernel tooling depends on it, seen on some ARM64 Jetson-like environments)
- Debian tooling for `.deb` builds, or `rpmbuild` for RPM builds

## Quick Start (Local Build + Install)

1. Build the kernel module:

```sh
cd kernel
make
```

2. Install the module to the running system:

```sh
cd ../scripts
sudo ./install_kernel.sh install
```

3. Install udev rules:

```sh
sudo ./install_udev_rules.sh install
```

4. Verify module load:

```sh
lsmod | grep nib310rio
```

## Uninstall (Local)

```sh
cd scripts
sudo ./install_kernel.sh uninstall
sudo ./install_udev_rules.sh uninstall
```

## Notes

- This project is Linux-specific and intended for out-of-tree kernel module deployment.
- Secure Boot/module signing is environment-specific and not handled by default scripts.
- Package scripts and local scripts both target predictable deployment of `nib310rio`
  while keeping architecture handling simple through source-based distribution.
