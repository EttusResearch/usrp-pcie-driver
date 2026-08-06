# nib310rio installer

This directory contains an experimental DKMS-based packaging flow for the
`nib310rio` kernel driver.

The generated packages install the driver source under:

- `/usr/src/nib310rio-<version>/`

At install time, the package scripts:

- check that DKMS, `make`, and `gcc` are installed
- verify that headers for the running kernel exist at `/lib/modules/$(uname -r)/build`
- build and install the module for the running kernel via DKMS
- install the udev rule and a `modules-load.d` entry
- install the userspace dev header to `/usr/include/nib310rio/nib310rio.h`

## Prerequisites On Target Host

Install runtime build dependencies before installing the package:

```sh
sudo apt update
sudo apt install -y dkms gcc make linux-headers-$(uname -r)
```

Notes for ARM64 Jetson-like systems:

- `dkms` may come from a higher-priority third-party repository and pull
  additional dependencies such as `pahole`.
- If `dkms` installation reports missing `pahole`, install it explicitly:

```sh
sudo apt install -y pahole
```
- If `dpkg -i` leaves `nib310rio-dkms` unconfigured due to missing dependencies,
  run:

```sh
sudo apt --fix-broken install -y
sudo dpkg --configure -a
```

The package format is intentionally source-based, so the same package can be
used on both `arm64` and `x86_64` systems.

## Layout

- `build-deb.sh`: Builds a `.deb` package without needing root.
- `build-rpm.sh`: Renders an RPM source payload and builds an RPM when
  `rpmbuild` is available.
- `common.sh`: Shared helper functions.
- `dkms.conf.in`: DKMS template rendered into the package.
- `debian/`: Debian package metadata templates.
- `rpm/`: RPM spec template.

## Usage

Build a Debian package:

```sh
cd installer
./build-deb.sh
```

Build an RPM package if `rpmbuild` is installed:

```sh
cd installer
./build-rpm.sh
```

Override the package version when needed:

```sh
VERSION=0.2.0 ./build-deb.sh
VERSION=0.2.0 ./build-rpm.sh
```

Clean generated build artifacts:

```sh
cd installer
./clean.sh
```

## Notes

- The package does not bundle kernel headers. The target system must provide
  headers for the running kernel.
- Exact compiler patch-version matching is not enforced. The install scripts
  only require a working `gcc`. The Debian `postinst` warns on a compiler
  major-version mismatch; the RPM `%post` does not currently emit that warning.
- Secure Boot is not handled here. Unsigned DKMS-built modules may fail to load
  on systems with Secure Boot enabled.
