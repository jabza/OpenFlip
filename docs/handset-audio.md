# TA-1168 audio on Linux 6.18.71

**The Wi-Fi RAM kernel cannot register the Nokia sound card yet.** The
playback SDK contains `libgstalsa.so` and ALSA PCM support. Software decoding
can be checked independently. Neither the decoder nor an ALSA plugin proves
that the speaker works.

## Local evidence

The inspected build was `/mnt/wsl/openflip-build/cover-ram.i8k4ky0l`, with
`kernel/.config` SHA-256
`e8543ae7fc80de3309226d4199ac165ecde77011c58f68544d31477bbc492da1`.
It enables `SOUND`, `SND`, `SND_PCM`, `SND_SOC` and `SND_SOC_QCOM`. The
[Wi-Fi profile](../board/nokia-beatles/wifi-6.18.fragment) enables Pronto
for WLAN and explicitly disables the modem loader, RMTFS and QRTR.

The [pinned Nokia DTB](../board/nokia-beatles/inputs.sha256) declares
`/soc@0/sound@7702000` as `qcom,msm8916-qdsp6-sndcard`, model `msm8916`.
The [cover overlay](../scripts/cover-driver-dt.py) changes only display GPIOs.

| Board path | Missing kernel selections in this build |
| --- | --- |
| Modem `remoteproc@4080000` → SMD edge 0 → `apr_audio_svc` | `QCOM_Q6V5_MSS`, `QCOM_APR` |
| Q6ASM MultiMedia1 PCM playback → Q6ADM routing → Q6AFE Primary MI2S RX (16) | `SND_SOC_QDSP6` including AFE clocks and DAIs |
| Card and internal codec pair | `SND_SOC_APQ8016_SBC`, `SND_SOC_MSM8916_WCD_DIGITAL`, `SND_SOC_MSM8916_WCD_ANALOG` |

The digital codec uses Q6AFE clock 50 at 9.6 MHz. The PM8916-compatible
analog codec uses PM8909 L5, S2 and L13 for I/O, TX/RX and mic bias.
GPIOs 59–64 select `cdc_pdm0`. The codec drivers under `sound/soc/codecs`
describe a candidate speaker route through RX3, PDM_RX3, SPK DAC and
SPK_OUT. The board's `audio-routing` lists only microphone bias connections.
Physical outputs and mixer settings still need verification.

## Next offline checks

1. Run `python3 -B scripts/radio-audit.py /mnt/wsl/openflip-build/work`.
   Its 53 audited source files match this snapshot. Its configuration
   report covers the older parity kernel. Check the chosen RAM build's
   own `kernel/.config` separately.
2. Prepare a separate playback DT copy. Drop `VoiceMMode1` and both BT-SCO
   links, including Q6AFE children 136 and 137. The [radio audit](radio-kernel.md#audio-before-calls)
   identifies the missing voice drivers and conflicting port IDs.
   `sound/soc/qcom/common.c` resolves every enabled CPU DAI.
   `qdsp6/q6afe-dai.c` reads every child, including disabled ones.
3. Check the driver dependencies above against that copy. Review modem
   firmware and [RMTFS access](radio-kernel.md#sim-and-modem) separately.
   The MSM8909 loader defaults to `auto_boot=false`. Adding modules alone
   cannot establish a running audio service.
4. Target 48 kHz stereo S16_LE PCM for a first software fixture, matching
   `msm8916_qdsp6_be_hw_params_fixup()` in `sound/soc/qcom/apq8016_sbc.c`.
   A later hardware test should establish APR availability, ALSA card and
   PCM registration, then verify a low-volume speaker route. Microphone,
   headset, earpiece and call audio each need separate tests.
