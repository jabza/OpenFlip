# TA-1168 connectivity profile

The opt-in [Wi-Fi RAM trial](wifi-handset-trial.md) stages only the WLAN
subset alongside WebKit. The package checks below remain independent.

The [fragment](../board/nokia-beatles/connectivity.fragment) selects candidate ARMv7 userspace packages for **offline evaluation**. The default OpenFlip configuration, RAM boot path and handset images are unchanged. The fragment supplies no handset firmware, kernel drivers, data service, Wi-Fi credentials or modem access. No association, registration, messaging or voice result follows from a Kconfig pass.

## Check or export

From the repository root under Linux or WSL, run `bash scripts/connectivity-config.sh --check`. Expect `OPENFLIP_CONNECTIVITY_CONFIG_OK`. The [checker](../scripts/connectivity-config.sh) uses the local Buildroot 2026.11 tree under `${WORK:-$HOME/.cache/openflip}`, Bash, Make, host C build tools, Python 3, and the cached Buildroot host `systemctl` or the system copy. It generates Buildroot's host Kconfig front end in a temporary output tree. It requests only the `defconfig` target. There is no package download, package compilation, image creation or device operation.

The test merges [openflip_defconfig](../configs/openflip_defconfig) with the fragment and checks the resolved `.config`. It verifies the original post-build hook still runs first. It runs the second hook twice on a synthetic target, followed by `systemctl --root=<temporary-target> preset-all`. Missing masks, a retained activation descriptor or an enabled unit fail the check. Negative fixtures cover an incorrect target, a symlink escaping the target, alternate D-Bus launchers, unexpected firmware and drivers, RMTFS, an instantiated service and a custom supplicant configuration.

To export the validated merged input for a later review, use a fresh directory. This command writes only the configuration.

```sh
profile=$(mktemp -d)
bash scripts/connectivity-config.sh --defconfig > "$profile/openflip-connectivity.defconfig"
```

Keep both hooks for any future filesystem build. Supply the normal OpenFlip shell inputs to the first hook and preserve executable mode on both scripts. The existing 128 MiB ext4 target has no measured space budget for these packages.

## Isolated package build

On the WSL `OPENFLIP_BUILD` ext4 volume, the [build helper](../scripts/connectivity-build.sh) uses the pinned source and tools under `/mnt/wsl/openflip-build/work`. It creates a private output, copies seven external-tree inputs and the download cache, and uses Buildroot's source checks for additional archives. It limits package builds to three workers and leaves the normal rootfs, WPE SDK and project snapshots alone.

```sh
bash scripts/connectivity-build.sh --build
# Replace the example with the directory printed after CONNECTIVITY_OUT.
bash scripts/connectivity-build.sh --check /mnt/wsl/openflip-build/connectivity.XXXXXXXX
python3 tests/connectivity-build.py /mnt/wsl/openflip-build/connectivity.XXXXXXXX
```

Use `--resume DIR` only for an interrupted build with unchanged inputs. The helper requests individual package targets and applies the connectivity guard directly to their private `output/target`. It skips filesystem generation and the native shell hook. Treat incomplete output as unguarded. Wait for `OPENFLIP_CONNECTIVITY_BUILD_OK`. Verification reads ARM ELF metadata and system files without executing the programs. No target directory from this check is suitable for boot or installation.

The first build and independent recheck passed. The eight ARM hard-float executables total **4,776,188 bytes** before filesystem stripping, excluding libraries and plug-ins. The checker found their direct dependencies, the Qualcomm SoC plug-in, its udev rules and all seven masks. Tests on a disposable copy rejected a missing mask, missing `qmicli`, a missing Qualcomm plug-in, an additional D-Bus launcher, a supplicant configuration and an unexpected firmware-directory file.

| Package group | Verified executables | Bytes |
| --- | --- | ---: |
| Cellular | `ModemManager`, `mmcli`, `qmicli` | 3,291,952 |
| QRTR | `qrtr-cfg`, `qrtr-lookup` | 29,756 |
| Wi-Fi | `iw`, `wpa_supplicant`, `wpa_cli` | 1,454,480 |

The private package tree also contains 43 ModemManager plug-ins and the `qmi-firmware-update` utility. Exclude the updater and review the minimum plug-in set when preparing a phone image.

## Resolved package choices

| Area | Buildroot 2026.11 result |
| --- | --- |
| ABI | ARM Cortex-A7 hard float, dynamic libraries, MMU, wide characters, threads, toolchain headers at least 4.15, systemd and udev. |
| Cellular control | ModemManager 1.24.2 with `LIBQRTR` selects its QMI backend, libqmi 1.38.0 and libqrtr-glib 1.4.0. The presence of libqrtr-glib also enables QRTR in the libqmi recipe. D-Bus, GLib and libgudev resolve. MBIM, AT commands over D-Bus and uqmi stay off. |
| QRTR | The independent `qrtr` 1.2 package installs tools. Its recipe disables the userspace name server and systemd service. The pinned 6.12.1 handset kernel provides the QRTR transport. RMTFS is excluded. |
| Wi-Fi | `iw`, libnl, wpa_supplicant 2.12 with nl80211, a local control socket and `wpa_cli`. The generated config includes `BGSCAN_SIMPLE`. D-Bus control, WEXT, WPS, AUTOSCAN, AP mode, EAP and WPA3 SAE are off. `wireless-regdb` 2026.09.03 supplies the database and detached signature. Acceptance by the handset kernel is untested. |
| IP | Empty automatic DHCP setting. ifupdown scripts, networkd, resolved, dhcpcd, NetworkManager, ConnMan, iwd and hostapd stay out of this profile. |

The relevant local recipes are `package/modem-manager`, `package/libqmi`, `package/libqrtr-glib`, `package/qrtr`, `package/rmtfs`, `package/wpa_supplicant`, `package/wireless-regdb` and `package/systemd` in the pinned Buildroot tree.

## Activation policy

**No service owns either radio in this profile.** Buildroot installs systemd units and runs presets later during filesystem creation. The post-build guard accepts only the configured output's canonical `target` directory and checks the profile again. It performs the following steps before the preset pass.

* Mask `ModemManager.service`, its D-Bus alias, the global supplicant service, its D-Bus alias and its plain, wired and nl80211 templates. Install an early disable preset for those units.
* Remove the two known D-Bus system activation descriptors if present. Reject unexpected direct launchers for those daemons and RMTFS. A systemd mask alone would leave direct D-Bus execution unchecked.
* Discard only Buildroot's exact sample supplicant configuration, which contains an open network. Refuse to overwrite a custom configuration. Reject stale ifupdown supplicant hooks, explicit supplicant instances, RMTFS or userspace QRTR name-service units and RMTFS binaries.
* Require nonempty `regulatory.db` and `regulatory.db.p7s` files. Reject other staged firmware and modules in the merged `/usr/lib` trees. The check examines file presence. The kernel must still verify the signature.

This is a build guard for the pinned clean tree. Privileged manual execution, later image overlays and a kernel with built-in radio loaders would fall outside its scope. Inspect the final assembled root and the actual phone staging list separately. In particular, [phone-system.py](../scripts/phone-system.py) selects a subset of Buildroot files. Copying individual daemons could omit these controls or required plugins. No remote filesystem service may expose factory modem storage during this phase.

Buildroot installs `wpa_supplicant.service` with `Type=dbus` and `-u` even though the selected binary uses socket control. The default service is unsuitable for this configuration. Keep the masks and use a single reviewed interface supervisor when Wi-Fi testing begins.

## ModemManager integration constraints

In 1.24.2, `src/mm-qrtr-bus-watcher.c` waits four seconds for WDS, NAS and DMS on the same node. A UIM response alone cannot establish that ModemManager will see the modem. The QRTR kernel-device adapter assigns `ID_MM_QCOM_SOC` and the physical ID `qcom-soc`. The matching udev rules group recognized WWAN, RPMSG and BAM-DMUX ports under that ID. Check actual node services and port grouping before treating the modem as ready.

The selected `data/org.freedesktop.ModemManager1.conf.nopolkit` policy limits bus-name ownership to root but permits all system-bus clients to send requests. **Keep activation blocked and that file out of the image.** The [phone service's policy](phone-service.md#who-can-do-what) closes ModemManager to everyone but that service. The recipe requests systemd suspend support while logind remains off. Test suspend and resume explicitly.

## Gates before a controlled integration

1. Constrain D-Bus access, review the staged units, aliases, udev rules and plug-ins, then validate the ModemManager suspend path. Measure final image footprint, startup, idle memory and power. Verify an offline boot with no radio process, radio driver or factory partition access.
2. Follow the [hardware gates](radio-bringup.md) and require a successful device-local firmware inventory. Introduce Wi-Fi alone in a separate reviewed configuration. One supervisor must own the interface and serialize firmware readiness, driver binding, association, IP configuration, DNS and teardown. Choose one IP owner. Confirm disconnection on demand and behaviour across sleep and resume.
3. Keep cellular activation separate. Audit RMTFS mappings and potential durable writes against a verified recovery plan before adding the service or loading MSS. Evaluate any further firmware-serving and mapper requirements. Order firmware and storage readiness before the processor, then QRTR service discovery, then a single ModemManager owner. Prevent concurrent direct modem control. Stop in reverse order and inhibit automatic retries after a failed prerequisite.
4. Validate SIM state, registration, SMS, cellular data and voice individually. Confirm routing and carrier coverage separately. The offline build establishes no hardware result.
