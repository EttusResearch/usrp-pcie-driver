# nib310rio DKMS `.deb` Test Guide

This is a minimal test procedure for validating the `nib310rio-dkms` and
`nib310rio-dev` Debian packages on a target Ubuntu/Debian host.

## 1. Copy Package To Test Host

```bash
scp nib310rio-dkms_0.1.0_all.deb <user>@<host>:/tmp/
scp nib310rio-dev_0.1.0_all.deb <user>@<host>:/tmp/
```

## 2. Install Prerequisites

```bash
sudo apt update
sudo apt install -y dkms gcc make linux-headers-$(uname -r)
```

If `dkms` install reports a missing `pahole` dependency, install it and retry:

```bash
sudo apt install -y pahole
sudo apt install -y dkms
```

If apt reports broken or unmet dependencies while installing `dkms`, run:

```bash
sudo apt --fix-broken install -y
sudo dpkg --configure -a
```

## 3. Install Packages

```bash
cd /tmp
sudo dpkg -i nib310rio-dkms_0.1.0_all.deb
sudo dpkg -i nib310rio-dev_0.1.0_all.deb
```

## 4. Validate DKMS Build/Install

```bash
dkms status | grep nib310rio
modinfo -n nib310rio
```

Expected:

- `dkms status` shows `nib310rio` installed for the running kernel.
- `modinfo -n nib310rio` points to a module under `/lib/modules/...`.

**Sample Install Output on Ubuntu using DEB package**
```
$ sudo dpkg -i ../installer/out/deb/nib310rio-dkms_0.1.0_all.deb
Selecting previously unselected package nib310rio-dkms.
(Reading database ... 315952 files and directories currently installed.)
Preparing to unpack .../nib310rio-dkms_0.1.0_all.deb ...
Unpacking nib310rio-dkms (0.1.0) ...
Setting up nib310rio-dkms (0.1.0) ...

Kernel preparation unnecessary for this kernel. Skipping...

Building module:
cleaning build area...
make -j12 KERNELRELEASE=6.8.0-124-generic -C kernel KDIR=/lib/modules/6.8.0-124-generic/build...
Signing module:
 - /var/lib/dkms/nib310rio/0.1.0/6.8.0-124-generic/x86_64/module/nib310rio.ko
Secure Boot not enabled on this system.
cleaning build area...

nib310rio.ko:
Running module version sanity check.
 - Original module
   - No original module exists within this kernel
 - Installation
   - Installing to /lib/modules/6.8.0-124-generic/updates/dkms/

depmod...
```

**Sample Install Output on RHEL using RPM package**
```
$ sudo dnf install ./nib310rio-dkms-0.1.0-1.noarch.rpm
Updating Subscription Management repositories.
Last metadata expiration check: 0:09:03 ago on Mon 13 Jul 2026 03:35:10 PM CDT.
Dependencies resolved.
==============================================================================================================================================================================================================================================================================================
 Package                                                              Architecture                                           Version                                                                  Repository                                                                         Size
==============================================================================================================================================================================================================================================================================================
Installing:
 nib310rio-dkms                                                       noarch                                                 0.1.0-1                                                                  @commandline                                                                       22 k
Installing dependencies:
 dkms                                                                 noarch                                                 3.4.1-1.el10_2                                                           epel                                                                              121 k
 kernel-devel-matched                                                 x86_64                                                 6.12.0-211.33.1.el10_2                                                   rhel-10-for-x86_64-appstream-rpms                                                 1.6 M

Transaction Summary
==============================================================================================================================================================================================================================================================================================
Install  3 Packages

Total size: 1.7 M
Total download size: 1.7 M
Installed size: 390 k
Is this ok [y/N]: y
Downloading Packages:
(1/2): dkms-3.4.1-1.el10_2.noarch.rpm                                                                                                                                                                                                                         339 kB/s | 121 kB     00:00
(2/2): kernel-devel-matched-6.12.0-211.33.1.el10_2.x86_64.rpm                                                                                                                                                                                                 2.3 MB/s | 1.6 MB     00:00
----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
Total                                                                                                                                                                                                                                                         1.3 MB/s | 1.7 MB     00:01
Running transaction check
Transaction check succeeded.
Running transaction test
Transaction test succeeded.
Running transaction
  Preparing        :                                                                                                                                                                                                                                                                      1/1
  Installing       : kernel-devel-matched-6.12.0-211.33.1.el10_2.x86_64                                                                                                                                                                                                                   1/3
  Installing       : dkms-3.4.1-1.el10_2.noarch                                                                                                                                                                                                                                           2/3
  Running scriptlet: dkms-3.4.1-1.el10_2.noarch                                                                                                                                                                                                                                           2/3
Created symlink '/etc/systemd/system/multi-user.target.wants/dkms.service' → '/usr/lib/systemd/system/dkms.service'.

  Installing       : nib310rio-dkms-0.1.0-1.noarch                                                                                                                                                                                                                                        3/3
  Running scriptlet: nib310rio-dkms-0.1.0-1.noarch                                                                                                                                                                                                                                        3/3
Deprecated feature: CLEAN (/usr/src/nib310rio-0.1.0/dkms.conf)
Creating symlink /var/lib/dkms/nib310rio/0.1.0/source -> /usr/src/nib310rio-0.1.0
Deprecated feature: CLEAN (/var/lib/dkms/nib310rio/0.1.0/source/dkms.conf)
Sign command: /lib/modules/6.12.0-211.16.1.el10_2.x86_64/build/scripts/sign-file
Signing key: /var/lib/dkms/mok.key
Public certificate (MOK): /var/lib/dkms/mok.pub

Building module(s)... done.
Signing module /var/lib/dkms/nib310rio/0.1.0/build/kernel/nib310rio.ko
Deprecated feature: CLEAN (/var/lib/dkms/nib310rio/0.1.0/source/dkms.conf)
Installing /lib/modules/6.12.0-211.16.1.el10_2.x86_64/kernel/drivers/misc//nib310rio.ko.xz
Running depmod... done.
Warning: The unit file, source configuration file or drop-ins of systemd-modules-load.service changed on disk. Run 'systemctl daemon-reload' to reload units.
Executing post-transaction command................................ done.

Installed products updated.

Installed:
  dkms-3.4.1-1.el10_2.noarch                                                            kernel-devel-matched-6.12.0-211.33.1.el10_2.x86_64                                                            nib310rio-dkms-0.1.0-1.noarch

Complete!
```



## 5. Secure Boot: MOK Enrollment (if required)

On systems with Secure Boot enabled, the module will build and install
successfully but will fail to load with:

```
modprobe: ERROR: could not insert 'nib310rio': Key was rejected by service
```

The `postinst` script detects this and prints guidance instead of failing.
Follow these steps to enroll a Machine Owner Key (MOK) so the module can be
signed and loaded.

### 5a. Install Secure Boot signing tools

```bash
sudo apt install -y shim-signed mokutil
```

Installing `shim-signed` generates a new MOK key pair under
`/var/lib/shim-signed/mok/` and stages it for enrollment.  You will be
prompted to set a one-time enrollment password.

### 5b. Reboot and enroll the key in firmware

Reboot the machine:

```bash
sudo reboot
```

When the blue **MOK Manager** screen appears (provided by the shim UEFI
bootloader):

1. Select **Enroll MOK**.
2. Select **Continue**.
3. Select **Yes**.
4. Enter the password you set during the `shim-signed` install.
5. Select **Reboot**.

The machine will boot normally after enrollment.  This step is one-time only;
subsequent reboots will not show the MOK screen unless you enroll or delete
keys again.

### 5c. Rebuild and reload the module

After the machine is back up, rebuild the DKMS module so it is signed with the
newly trusted key:

```bash
sudo dkms remove nib310rio/0.1.0 --all || true
sudo dkms add -m nib310rio -v 0.1.0
sudo dkms build  -m nib310rio -v 0.1.0 -k "$(uname -r)"
sudo dkms install -m nib310rio -v 0.1.0 -k "$(uname -r)" --force
sudo depmod -a
sudo modprobe nib310rio
```

### 5d. Confirm signing and loading

```bash
# Secure Boot state
mokutil --sb-state

# Confirm the module was signed with the enrolled MOK
modinfo nib310rio | grep -i signer

# Confirm the module is loaded
lsmod | grep nib310rio
```

Expected output:

- `mokutil --sb-state` → `SecureBoot enabled`
- `modinfo` shows a `signer:` line referencing your MOK certificate CN.
- `lsmod` shows `nib310rio` loaded.

## 6. Validate Module + Rules + Dev Header (Secure Boot not required)

```bash
lsmod | grep nib310rio || sudo modprobe nib310rio
test -f /usr/lib/udev/rules.d/99-nib310rio.rules && echo "udev rule present"
test -f /etc/modules-load.d/nib310rio.conf && echo "autoload config present"
test -f /usr/include/nib310rio/nib310rio.h && echo "dev header present"
```

## 7. Cleanup / Uninstall Test

```bash
sudo dpkg --purge nib310rio-dev nib310rio-dkms
dkms status | grep nib310rio || echo "dkms entry removed"
```

## Pass Criteria

- `dpkg -i` completes without errors.
- `dkms status` reports `nib310rio` installed for the current kernel.
- Module path resolves via `modinfo -n nib310rio`.
- Udev rule and modules-load file exist after install.
- `/usr/include/nib310rio/nib310rio.h` is present after `nib310rio-dev` install and removed after purge.
- Package purge completes and DKMS entry is removed.
