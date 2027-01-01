# Run from Linux / WSL. Build on a native Linux filesystem, even for a Windows checkout.
SHELL := /bin/bash
WORK ?= $(HOME)/.cache/openflip
JOBS ?= 6
CROSS_COMPILE ?= arm-linux-gnueabihf-
KERNEL := $(WORK)/linux-6.18.71
KOUT := $(WORK)/kernel
BR := $(WORK)/buildroot-2026.11
BOUT := $(WORK)/rootfs
LVGL := $(WORK)/lvgl-9.4.0
LVOUT := $(WORK)/lvgl-arm
export OPENFLIP_NATIVE_BINARY := $(WORK)/openflip-shell
export BR2_DL_DIR := $(WORK)/dl
export KBUILD_BUILD_USER := openflip
export KBUILD_BUILD_HOST := builder
KMAKE = $(MAKE) -C $(KERNEL) O=$(KOUT) ARCH=arm CROSS_COMPILE=$(CROSS_COMPILE)
BRMAKE = $(MAKE) -C $(BR) O=$(BOUT) BR2_EXTERNAL=$(CURDIR) BR2_JLEVEL=$(JOBS)
.PHONY: all kernel rootfs config audit smoke test simulator early lvgl shell frames
all: kernel rootfs

$(KERNEL)/Makefile:
	bash scripts/fetch.sh linux "$(WORK)"
$(BR)/Makefile:
	bash scripts/fetch.sh buildroot "$(WORK)"
$(LVGL)/CMakeLists.txt:
	bash scripts/fetch.sh lvgl "$(WORK)"
$(WORK)/downloads/qcom-msm8905-nokia-beatles.dts:
	bash scripts/fetch.sh reference "$(WORK)"

$(KOUT)/.config: board/armv7/linux.config $(KERNEL)/Makefile
	mkdir -p "$(KOUT)"
	cp $< $@
	$(KMAKE) olddefconfig
kernel: $(KOUT)/.config
	python3 scripts/check-config.py board/armv7/linux.config $<
	$(KMAKE) -j$(JOBS) zImage

config: $(BR)/Makefile
	$(BRMAKE) openflip_defconfig
	python3 scripts/check-config.py configs/openflip_defconfig $(BOUT)/.config
lvgl: config $(LVGL)/CMakeLists.txt
	$(BRMAKE) toolchain
	cmake -S $(LVGL) -B $(LVOUT) -DCMAKE_TOOLCHAIN_FILE=$(BOUT)/host/share/buildroot/toolchainfile.cmake \
		-DCMAKE_BUILD_TYPE=MinSizeRel -DBUILD_SHARED_LIBS=OFF -DLV_BUILD_CONF_PATH=$(CURDIR)/native/lv_conf.h \
		-DCONFIG_LV_BUILD_EXAMPLES=OFF -DCONFIG_LV_BUILD_DEMOS=OFF -DCONFIG_LV_USE_THORVG_INTERNAL=OFF
	cmake --build $(LVOUT) --target lvgl -j$(JOBS)
shell: lvgl
	python3 scripts/brand-header.py > $(WORK)/brand.h
	$(BOUT)/host/bin/arm-linux-gcc -std=c11 -Wall -Wextra -Werror -Os -I$(LVGL) -I$(WORK) -Inative -DLV_CONF_INCLUDE_SIMPLE \
		-DLV_LVGL_H_INCLUDE_SIMPLE native/shell.c native/handset.c native/cover.c native/power.c native/vt323_*.c native/ink_*.c $(LVOUT)/lib/liblvgl.a -lm -o $(OPENFLIP_NATIVE_BINARY)
rootfs: shell
	test -x board/armv7/post-build.sh || chmod +x board/armv7/post-build.sh
	$(BRMAKE)

audit: $(KERNEL)/Makefile $(WORK)/downloads/qcom-msm8905-nokia-beatles.dts
	python3 scripts/audit.py "$(KERNEL)" "$(WORK)/downloads/qcom-msm8905-nokia-beatles.dts"

early: kernel
	mkdir -p $(KOUT)/probe
	$(CROSS_COMPILE)gcc -Wall -Wextra -Werror -Os -static -s tests/init.c -o $(KOUT)/probe/init
	cd $(KOUT)/probe && echo init | cpio -o -H newc --owner=0:0 > ../probe.cpio
	bash scripts/qemu.sh "$(WORK)" early
smoke: all
	bash scripts/qemu.sh "$(WORK)" systemd
.PHONY: smoke-ro
smoke-ro: all
	bash scripts/qemu.sh "$(WORK)" squashfs
frames: shell
	mkdir -p out/frames
	cd out/frames && timeout 30s qemu-arm -cpu cortex-a7 -L $(BOUT)/staging $(OPENFLIP_NATIVE_BINARY) --frames
	node tests/frames.cjs
test:
	node --test tests/*.test.js
simulator:
	python3 -m http.server 2720 --bind 127.0.0.1 --directory simulator

# Keep the experimental browser and ICU out of the base runtime image.
.PHONY: web-source jsc jsc-test wpe wpe-sdk-config wpe-configure
WPE_SDK := $(WORK)/wpe-sdk
wpe-sdk-config: $(BR)/Makefile
	mkdir -p "$(WPE_SDK)"
	grep -vE '^(BR2_ROOTFS_|BR2_TARGET_ROOTFS_)' configs/openflip_defconfig > "$(WPE_SDK)/sdk.defconfig"
	cat configs/wpe-sdk.fragment >> "$(WPE_SDK)/sdk.defconfig"
	$(MAKE) -C $(BR) O=$(WPE_SDK) BR2_EXTERNAL=$(CURDIR) BR2_DEFCONFIG=$(WPE_SDK)/sdk.defconfig defconfig
	python3 scripts/check-config.py "$(WPE_SDK)/sdk.defconfig" "$(WPE_SDK)/.config"
web-source:
	python3 scripts/prepare-wpe.py "$(WORK)"
jsc: web-source config
	$(BRMAKE) icu-install-staging host-ninja host-gperf
	WORK="$(WORK)" bash scripts/engine.sh jsc
jsc-test: jsc
	WORK="$(WORK)" bash scripts/engine.sh test
wpe: web-source
	WORK="$(WORK)" bash scripts/engine.sh wpe
wpe-configure: web-source
	WORK="$(WORK)" bash scripts/engine.sh wpe-configure

# A separate, no-storage diagnostic image for the real board. Never flashes.
.PHONY: phone-probe phone-boot-probe phone-loader phone-ui phone-system phone-squashfs
phone-squashfs: kernel frames
	bash scripts/phone-probe.sh "$(WORK)" --system --squashfs
phone-system: kernel frames
	bash scripts/phone-probe.sh "$(WORK)" --system
phone-ui: kernel frames
	bash scripts/phone-probe.sh "$(WORK)" --ui
phone-loader: frames
	bash scripts/phone-loader.sh "$(WORK)"
phone-probe: kernel frames
	bash scripts/phone-probe.sh "$(WORK)"
phone-boot-probe: kernel frames
	bash scripts/phone-probe.sh "$(WORK)" --boot-probe

# Build offline tests only. USB execution is a separate opt-in step.
.PHONY: stock-kit stock-kit-jsc
stock-kit: shell
	bash scripts/stock-kit.sh "$(WORK)"
stock-kit-jsc: shell jsc-test
	bash scripts/stock-kit.sh "$(WORK)" --jsc
