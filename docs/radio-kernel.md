# TA-1168 radio and voice on Linux 6.18.71

[Radio bring-up](radio-bringup.md) · [Kernel parity](kernel-parity.md) · [Offline audit](../scripts/radio-audit.py)

**The current parity build cannot detect a SIM or route a call.** The Nokia board tree has 20 radio and sound compatibles in this audit. Sixteen have matching driver entries in the checked source. The build disables the modem loader, QRTR, RMTFS shared memory, WWAN and sound. Four voice bindings lack drivers, and two Bluetooth audio IDs conflict with upstream definitions.

## Reproduce the audit

After preparing the cached phone inputs and parity kernel, run the following from the repository root in Linux or WSL.

```sh
python3 scripts/radio-audit.py ~/.cache/openflip
```

The script checks the [reference DTB and 6.12 kernel configuration](../board/nokia-beatles/inputs.sha256), 53 files in `linux-beatles-6.18.71` and the reference build recipe if present. It reports the hash and disabled symbols in `kernel-beatles/.config`. No network, firmware, device or build access is required beyond reading those files. A changed pinned input or broken DT relationship fails the audit. A successful inspection currently prints `OPENFLIP_RADIO_AUDIT_COMPLETE  BLOCKED`. A configured module still needs packaging and probe tests.

## Check the modem-only configuration

Run the [configuration check](../scripts/radio-config.sh) against an existing parity source tree and ARM toolchain. On the dedicated WSL volume use

```sh
bash scripts/radio-config.sh /mnt/wsl/openflip-build/work
```

The optional path defaults to `$WORK` or `~/.cache/openflip`. The helper resolves the original parity request, merges [radio-6.18.fragment](../board/nokia-beatles/radio-6.18.fragment), then runs ARM `olddefconfig` again in a private temporary directory. It removes the directory on exit. The shared source and output stay unchanged. `OPENFLIP_RADIO_CONFIG_OK` verifies the exact configuration changes and Kbuild names. No kernel, module or handset image is produced.

| Group | Expected module names |
| --- | --- |
| Modem and lifecycle | `qcom_q6v5_mss`, `qcom_q6v5`, `qcom_common`, `qcom_pil_info`, `qcom_sysmon` |
| Firmware support and shared memory | `mdt_loader`, `rmtfs_mem` |
| QMI and transport | `qmi_helpers`, `qrtr`, `qrtr-smd` |
| Optional WWAN paths | `wwan`, `rpmsg_wwan_ctrl`, `qcom_bam_dmux` |

All 13 selections resolve to `m`. Eight built-ins are added, including the boolean `REMOTEPROC` framework, module support, strict module memory permissions and device coredumps. The helper lists all eight and rejects other changes. The previous built-ins stay enabled. Audio, WLAN, Bluetooth, the remoteproc character device and RMNET remain off.

## Compile and verify offline

The optional build requires the `OPENFLIP_BUILD` volume mounted at `/mnt/wsl/openflip-build`, with the cached source and tools under `work/`. Use the path printed after `RADIO_OUT` for the second command.

```sh
bash scripts/radio-config.sh --build
bash scripts/radio-config.sh --check /mnt/wsl/openflip-build/radio-kernel.XXXXXXXX
```

`--build` keeps the ARM `zImage`, modules, logs and `SHA256SUMS` in a new private `mktemp` directory on that volume. Kbuild uses at most three jobs. `--check` regenerates the configuration separately and reads the retained output. Both check the ARM image and ELF headers, release, exact module set, module version strings, dependencies and symbol imports against `Module.symvers`. The 19-file manifest detects local changes. Neither mode installs or loads modules, packages an image or contacts a phone.

The first offline `6.18.71-openflip` build passed `OPENFLIP_RADIO_BUILD_OK` with a 5,449,080-byte `zImage`, 13 modules totalling 210,128 bytes and no unresolved strong imports. Modem startup and SIM detection remain untested.

**Keep the modules out of probe images.** The helper checks that the MSS driver sets `auto_boot=false` before registration and that the core honours it. The kernel modprobe path is empty. Userspace can still load modules directly, and remoteproc sysfs can request a start. Module unloading, signing and symbol versioning are disabled. Keep the matching kernel and modules together. Review udev loading, crash dumps, firmware and RMTFS access before any live test.

## SIM and modem

1. **Keep L14 and L15 under modem control.** The board describes both PM8909 rails at 1.8–3.0 V. Bananarchy [patch 0010](https://code.luxferre.top/luxferre/bananarchy/raw/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/patches/kernel/0010-msm8909-rpm-lpm-bimc-wcd-ldo-uart.patch) seeded their enabled state so Linux could switch them off during late cleanup. [Patch 0019](https://code.luxferre.top/luxferre/bananarchy/raw/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/patches/kernel/0019-msm8909-pm8909-uim-ldo-keep.patch) removed them from that list. Upstream `drivers/regulator/qcom_smd-regulator.c` already zero-initialises the state and has no such override. Keep both regulator definitions and check for this regression if importing power patches.
2. **Keep the modem configuration separate.** Preserve the working SMD, SMEM and RPM dependencies. The MSM8909 loader defaults to `mba.mbn` and `modem.mdt` with automatic boot disabled. The DT reserves 1 MiB for MBA, 85 MiB for MPSS and 3 MiB for RMTFS client 1.
3. **Review firmware and RMTFS mappings before starting MPSS.** The service can modify persistent calibration. During a later authorised test, check the IPCRTR transport, QMI UIM availability, card state and registration separately. Never retry a PIN automatically. The 6.18 PD mapper has no domain table for MSM8909. Investigate actual service requests before adding a daemon. BAM-DMUX and RMNET are separate data-path tests.

## Audio before calls

The card references `VoiceMMode1`, but upstream lacks `qcom,q6mvm`, `qcom,q6cvs`, `qcom,q6cvp` and `qcom,q6voice-dais`. The reference kernel already included Q6Voice. [Patch 0001](https://code.luxferre.top/luxferre/bananarchy/raw/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/patches/kernel/0001-msm8909-qdsp6-voice-sound-nokia-argon-6.12.patch) modifies that stack. It cannot supply the whole port by itself.

For local playback and capture, use a separate test tree without the unresolved voice link, both internal BT-SCO links and their matching Q6AFE DAI child nodes. [Patch 0005](https://code.luxferre.top/luxferre/bananarchy/raw/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/patches/kernel/0005-msm8909-qdsp6-bt-sco-support.patch) assigns IDs 136 and 137 to SCO RX and TX. Upstream `include/dt-bindings/sound/qcom,q6dsp-lpass-ports.h` assigns them to `USB_RX` and `LPI_MI2S_RX_0`. Reconcile the bindings before restoring Bluetooth audio.

Check APR, QDSP6, APQ8016 and both MSM8916 codecs against a registered ALSA card. Validate earpiece and microphone routing, then port the complete voice services and DAI together. Test two-way speech and carrier IMS separately.
