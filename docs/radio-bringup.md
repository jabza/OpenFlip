# TA-1168 radio bring-up

The **first useful handset test is a firmware inventory with the radios off**. The booted kernel has the right transport drivers and the board description enables both radio processors. The current RAM build omits their loadable drivers, firmware paths and control services. OpenFlip has yet to establish Wi-Fi, SIM detection, SMS or a voice call on this phone.

## Exact scope

* International Nokia 2720 Flip TA-1168, factory release 22.01.17.02, MSM8905, ARMv7. The [stock observations](handset-tests.md) and [partition map](../board/nokia-beatles/ta-1168-22.01.17.02.csv) identify this variant. The number of usable SIM slots, carrier and IMS provisioning remain unverified. Results from TA-1175 or a dual-SIM handset cannot settle those questions.
* The handset baseline is **6.12.1-msm8916**. The [OpenFlip input manifest](../board/nokia-beatles/inputs.sha256) locks the kernel, config, System.map and DTB. [phone-sources.py](../scripts/phone-sources.py) pins [Bananarchy revision 8b7d5d1](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5) and the postmarketOS ARMv7 `linux-postmarketos-qcom-msm8916-6.12.1-r5.apk`. The reference [board tree](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/devices/nokia-beatles/qcom-msm8905-nokia-beatles.dts) agrees with the pinned DTB on the nodes below.
* The **6.18.71** QEMU config disables modules, remoteproc, QRTR and WLAN. Its source tree includes MSM8909 MSS and Pronto v3 support, but its Qualcomm audio build files lack the port's Q6Voice entries. A 6.18 handset build needs a board config, a voice and regulator patch review, and modules rebuilt for that kernel.

## What the cached files establish

| Path | Evidence in the pinned DTB and kernel config | Still required |
| --- | --- | --- |
| Wi-Fi | Enabled `/soc/remoteproc@a21b000`, `qcom,pronto-v3-pil`, WCN3620 Iris, `WCNSS_CTRL` over SMD edge 6 and `qcom,wcnss-wlan`. CFG80211, MAC80211 and RFKILL are built in. | WCNSS loader, control and WLAN modules, local firmware and NV calibration, signed regulatory database, station and IP configuration. |
| Cellular | Enabled `/soc/remoteproc@4080000` with `qcom,msm8909-mss-pil`, MBA and MPSS reserved memory, Hexagon SMD edge 0 and BAM-DMUX. QRTR, QRTR_SMD, RPMSG_QCOM_SMD, SMEM, RMTFS memory and QMI helpers are built in. | MSS loader, device firmware, remote filesystem service, QMI services and a userspace modem owner. Test the WWAN data path independently of QMI control. |
| Voice | APR channel `apr_audio_svc`, Q6MVM/CVS/CVP, `qcom,q6voice-dais` and `VoiceMMode1` on the enabled `qcom,msm8916-qdsp6-sndcard`. ALSA PCM and ASoC core are built in. | DSP and codec modules, a validated call mixer route, microphone and earpiece tests and call-state integration. |

**Offline module check.** The offline check matched the APK digest against the script, inspected its compressed ELF modules and followed their `depends` entries. Each selected root reports `6.12.1-msm8916 SMP preempt mod_unload ARMv7 p2v8`. Every strong undefined symbol name in the groups below appeared in the pinned kernel's `__ksymtab_` entries or another module in the same group. The byte counts are decompressed file sizes. The groups overlap. This checks names only. It cannot prove ABI, probe success, audio quality or power behaviour. The pinned kernel disables `CONFIG_MODVERSIONS`.

| Candidate roots, with dependencies counted | Files | Bytes | Unresolved names |
| --- | ---: | ---: | ---: |
| `qcom_wcnss_pil`, `wcn36xx` | 6 | 170,724 | 0 |
| `qcom_q6v5_mss`, `qcom_pd_mapper`, `rpmsg_wwan_ctrl`, `qcom_bam_dmux`, `rmnet` | 10 | 167,980 | 0 |
| `q6voice-dai`, `q6cvs`, `q6afe-dai`, `q6afe-clocks`, `q6asm-dai`, `snd-soc-apq8016-sbc`, `snd-soc-msm8916-analog`, `snd-soc-msm8916-digital` | 22 | 711,328 | 0 |

These are candidate sets, including optional transports. The [port build script](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/scripts/build-kernel-audio.sh) replaces the base package's `wcn36xx`, QDSP6, sound card and codec modules with patched builds. Use matching builds for the handset, pin each selected module, and repeat the dependency check on those exact files. Review patch 0019 for PM8909 UIM supply preservation and patches 0001, 0011, 0015 and 0017 for audio. The stock APK results above do not include those changes.

## Completed firmware inventory

The [hardware run](handset-boot.md#storage-tests) found MBA, 18 required modem segments, seven required WCNSS segments and WLAN NV. Firmware presence alone says nothing about SIM registration. The [driver audit](radio-kernel.md) and [Buildroot profile](connectivity.md) describe the next dependencies. The separate [preservation tool](preservation.md) is excluded from radio tests.

1. Leave the [metadata-only storage probe](../native/probe/storage.c) intact. Exercise a separate, opt-in reader on synthetic FAT and ext4 fixtures first. Include missing segments, symlinks outside the mount, ambiguous partition names, wrong geometry and a filesystem requiring recovery. Fail closed on those cases.
2. In a dedicated RAM test, require a current `MATCH` for all 33 partitions and the expected non-removable eMMC. Resolve by parent, label and geometry. Permit only `modem` (partition 22, 172,032 sectors) and `persist` (29, 65,536 sectors). Check filesystem type before using a read-only mount with device nodes, execution and setuid disabled. For ext4 explicitly suppress journal replay with `noload`. Stop on an unclean image. Keep the remoteproc modules and RMTFS service absent.
3. Check only for the requested firmware families below and that referenced segments are present and non-empty. Record booleans or counts and an error category. Keep paths, calibration, network names, identifiers, phone numbers and message bodies out of logs. Unmount and exit. Do not export factory files.
4. Pass when the layout matches, firmware and calibration can be resolved, no radio processor was started, and the run completed without a disk write. Missing files are a useful diagnostic. Resolve the stock naming or layout before adding drivers.

The [Bananarchy manual, troubleshooting and §5.4](https://code.luxferre.top/luxferre/bananarchy/src/commit/8b7d5d1f86a6fc4574086c0bca4f22b355dee8a5/MANUAL.md) describes exposing factory files before device probing. Preserve that ordering under systemd. Keep firmware local to the handset and out of the release image. The [RAM init](../native/probe/init.c) loads an explicit module list and [phone-system.py](../scripts/phone-system.py) stages a minimal subset of Buildroot. Enabling packages in a defconfig alone will not install the modules, firmware links, udev rules, D-Bus policy, plugins and units into this image.

## Subsequent hardware gates

### Wi-Fi first

* Resolve `wcnss.mdt` and its referenced payloads plus the device-specific `wlan/prima/WCNSS_qcom_wlan_nv.bin`. Stage the signed `regulatory.db` and `regulatory.db.p7s` from `BR2_PACKAGE_WIRELESS_REGDB`. The kernel requires a signed database.
* In a separate Wi-Fi test, make firmware available before binding the loader. The six-module candidate consists of `qcom_common`, `qcom_pil_info`, `mdt_loader`, `qcom_wcnss_pil`, `wcnss_ctrl` and `wcn36xx`. Resolve module dependencies and modaliases for the chosen builds. Identify Pronto by its device-tree node because remoteproc numbering can vary. Verify a running processor, a bound control channel and a registered wireless PHY. Leave the modem and Bluetooth disabled for this test.
* Then test a known access point using Buildroot `iw`, `wpa_supplicant` with nl80211, and an IP and DNS client. The [base config](../configs/openflip_defconfig) disables systemd-networkd and resolved. Enable them or supply an equivalent pair explicitly. Check association, address, DNS, time, HTTPS and reconnect after lid cycles separately.

### Cellular control and SMS

* The cached MSS driver contains `modem.mdt`, `mba.mbn` and `mba.b00`. Determine the exact MBA request on this build and the required segment set. Keep the two possible MBA names distinct. Confirm the firmware paths before loading `qcom_q6v5_mss` with `qcom_q6v5`, `qcom_common`, `qcom_pil_info` and `mdt_loader`.
* The board reserves 3 MiB of RMTFS shared memory for client 1. The separate `rmtfs` service can expose `modemst1`, `modemst2`, `fsg` and `fsc` to firmware. Treat modem startup as potentially persistent. Keep these partitions outside OS slots, verify recovery coverage and audit service mappings and write behaviour before enabling it. Never use blank calibration substitutes.
* Buildroot 2026.11 includes `BR2_PACKAGE_QRTR`, `BR2_PACKAGE_RMTFS` and `BR2_PACKAGE_MODEM_MANAGER_LIBQRTR` under `BR2_PACKAGE_MODEM_MANAGER`. The latter selects QMI and libqrtr-glib for ModemManager 1.24.2. Check separately for QRTR firmware file requests that would need `tqftpserv` and process-domain discovery that would need the kernel PD mapper. Establish one owner of modem operations and publish reduced status over D-Bus. Record QRTR service availability, SIM state and registration independently. Never automate PIN retries.
* Test one SIM first. Confirm incoming and outgoing SMS on consented test numbers, including multipart text, delivery after standby and interruption while typing. Test cellular data separately with the observed APN and WWAN framing. An enumerated interface alone says nothing about registration or delivery.

### Voice and release

Check the ALSA card and local capture/playback first. Reproduce the reference's ModemManager and `q6voiced` routing or implement an equivalent reviewed route. The local Buildroot package tree has ALSA and ModemManager but no `q6voiced` package. Test call signalling, ringing with the lid closed, answer/end keys, two-way earpiece audio, speaker and headset, then routing restoration. Verify LTE-only calling and IMS registration per claimed carrier independently of data and SMS. Repeat after power-policy changes and under browser memory pressure. Keep emergency-call qualification separate through an authorised facility, as specified in the [release criteria](roadmap.md).
