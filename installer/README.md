# nib310rio installer

This directory contains an experimental packaging flow for the `nib310rio`
kernel driver and its userspace development header.

The generated packages are:

- `nib310rio-dkms`: installs driver source under `/usr/src/nib310rio-<version>/`
  and performs DKMS module build/install at package install time.
- `nib310rio-dev`: installs userspace development header to
  `/usr/include/nib310rio/nib310rio.h`.

At install time, `nib310rio-dkms` package scripts:

- check that DKMS, `make`, and `gcc` are installed
- verify that headers for the running kernel exist at `/lib/modules/$(uname -r)/build`
- build and install the module for the running kernel via DKMS
- install the udev rule and a `modules-load.d` entry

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

Both packages are intentionally source/header based, so the same package can be
used on both `arm64` and `x86_64` systems.

## Layout

- `build-deb.sh`: Builds a `.deb` package without needing root.
- `build-deb-source-packages.sh`: Builds Debian source packages for Launchpad.
- `test-deb-source-packages.sh`: Builds and validates `.deb` files from source
  packages without installing them.
- `build-rpm.sh`: Renders an RPM source payload and builds an RPM when
  `rpmbuild` is available.
- `common.sh`: Shared helper functions.
- `dkms.conf.in`: DKMS template rendered into the package.
- `debian/`: Debian package metadata templates.
- `debian-source/`: Debian source package metadata for `dpkg-buildpackage`,
  used by `build-deb-source-packages.sh`. `changelog.in` is the tracked,
  cumulative changelog template (`@VERSION@`, `@RELEASE@`, `@MAINTAINER@`,
  and `@CHANGELOG_DATE@` are substituted per release at build time), mirroring
  how `uhddev/host/cmake/debian/changelog` is maintained for UHD.
- `rpm/`: RPM spec template.

Both Debian and RPM packages install the package-owned udev rule under
`/usr/lib/udev/rules.d/`. The standalone helper in `scripts/` uses
`/etc/udev/rules.d/` for a local administrator-managed override.

## Usage

Build Debian packages (`nib310rio-dkms` and `nib310rio-dev`):

```sh
cd installer
./build-deb.sh
```

Build RPM packages if `rpmbuild` is installed:

```sh
cd installer
./build-rpm.sh
```

Override the package version when needed:

```sh
VERSION=0.2.0 ./build-deb.sh
VERSION=0.2.0 ./build-rpm.sh
```

Build source packages for the Ubuntu releases supported by the PPA:

```sh
cd installer
VERSION=0.2.0 ./build-deb-source-packages.sh
```

The script writes the `.orig.tar.xz`, `.dsc`, `.debian.tar.*`, and signed
`_source.changes` files to `installer/out/source`. Review the generated
`_source.changes` files before uploading them with `dput`.

The upload step is opt-in. Build and upload signed source packages to the
default UHD PPA, with a confirmation prompt:

```sh
VERSION=0.2.0 UPLOAD=1 ./build-deb-source-packages.sh
```

The destination is fixed to `ppa:ettusresearch/uhd`, matching the UHD upload
script. Set `FORCE_YES=1` only for controlled automation. Uploading requires a
clean checkout, signed source packages, a configured GPG key, and `dput`.

For local testing before committing the packaging changes, the repository
cleanliness check and GPG signing can be bypassed explicitly:

```sh
ALLOW_DIRTY=1 UNSIGNED=1 VERSION=0.2.0 ./build-deb-source-packages.sh
```

Do not use those overrides for an upload. Launchpad requires a clean source
tree and signed source-package metadata.

Build and test binary packages from the generated source packages without
installing them:

```sh
RELEASES=jammy ./test-deb-source-packages.sh
```

The tested `.deb` files are copied to `installer/out/test-debs`. The test
checks package metadata, expected files, and maintainer-script syntax. If
`lintian` is installed, it also runs Lintian and reports warnings without
failing the test. Set `KEEP_BUILD_DIRS=1` to retain the temporary extracted
source trees for debugging.

Install package examples:

```sh
# Runtime driver module support
sudo dpkg -i nib310rio-dkms_<version>_all.deb

# Build-time userspace header for software that depends on nib310rio.h
sudo dpkg -i nib310rio-dev_<version>_all.deb
```

Clean generated build artifacts:

```sh
cd installer
./clean.sh
```

## CI Pipeline

Azure pipeline [.ci/kernel-packages.yml](../.ci/kernel-packages.yml)
builds both package types:

- `nib310rio-dkms` (`.deb` and `.rpm`)
- `nib310rio-dev` (`.deb` and `.rpm`)

Behavior:

- On pull requests and branch pushes, artifacts are built and uploaded as
  pipeline artifacts.
- On tags matching `v*`, a release bundle artifact is published with checksums.

## Release Playbook

Use this procedure to publish release assets for both `nib310rio-dkms` and
`nib310rio-dev`.

### 1. Prepare release commit

1. Ensure package content and docs are complete.
2. Add a new entry to `installer/debian-source/changelog.in` describing what
   changed in this release (keep the `@VERSION@`, `@RELEASE@`,
   `@MAINTAINER@`, and `@CHANGELOG_DATE@` placeholders in the new entry's
   header/footer lines; only the bullet list is release-specific text).
   This keeps a real, reviewable package history, the same way UHD maintains
   `host/cmake/debian/changelog`.
3. Ensure local package builds pass:

```sh
cd installer
./clean.sh
VERSION=<X.Y.Z> ./build-deb.sh
VERSION=<X.Y.Z> ./build-rpm.sh
```

### 2. Create and push release tag

Create an annotated tag that matches `v*` so the publish stage runs.

```sh
git tag -a v<X.Y.Z> -m "nib310rio packages v<X.Y.Z>"
git push origin v<X.Y.Z>
```

### 3. Monitor pipeline

1. Open Azure Pipelines and run `.ci/kernel-packages.yml`.
2. Verify `build_deb` and `build_rpm` complete successfully.
3. Verify `publish_release_bundle` runs (tag builds only).

### 4. Verify release assets

In pipeline artifacts for `v<X.Y.Z>`, confirm these artifacts exist:

- `nib310rio-deb-packages`
- `nib310rio-rpm-packages`
- `nib310rio-release-assets`

Within the release bundle, confirm these assets exist:

- `nib310rio-dkms_<X.Y.Z>_all.deb`
- `nib310rio-dev_<X.Y.Z>_all.deb`
- `nib310rio-dkms-<X.Y.Z>-1.noarch.rpm`
- `nib310rio-dev-<X.Y.Z>-1.noarch.rpm`
- Source RPMs (`*.src.rpm`)
- Rendered specs (`*.spec`) and source tarballs (`*.tar.gz`)
- `SHA256SUMS.txt` in `nib310rio-release-assets`

Validate checksums after download:

```sh
sha256sum -c SHA256SUMS.txt
```

### 5. Manual build-only runs (no release bundle)

For pre-release validation, run the pipeline manually:

1. Queue `.ci/kernel-packages.yml` from Azure Pipelines.
2. Leave `package_version` as `auto` to derive the version automatically, or
   set it explicitly (for example `0.2.0-rc1`).
3. Download `nib310rio-deb-packages` and `nib310rio-rpm-packages` artifacts.

Manual runs without a `v*` tag will not publish `nib310rio-release-assets`.

## Notes

- The `nib310rio-dkms` package does not bundle kernel headers. The target
  system must provide
  headers for the running kernel.
- Exact compiler patch-version matching is not enforced. The install scripts
  only require a working `gcc`. The Debian `postinst` warns on a compiler
  major-version mismatch; the RPM `%post` does not currently emit that warning.
- Secure Boot is not handled here. Unsigned DKMS-built modules may fail to load
  on systems with Secure Boot enabled.
