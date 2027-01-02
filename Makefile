# Run from Linux / WSL. Build on a native Linux filesystem, even for a Windows checkout.
SHELL := /bin/bash
WORK ?= $(HOME)/.cache/openflip
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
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

# Buildroot keeps what it compiled for another processor setting. $(1): its folder, $(2): the new settings.
define fresh
	@if [ -f "$(1)/.config" ] && grep -E '^BR2_(arm|ARM|cortex|TOOLCHAIN)' "$(2)" | grep -qvxFf "$(1)/.config"; then \
		echo "New processor settings: $(1) is built from the start"; $(MAKE) -s -C $(BR) O=$(1) BR2_EXTERNAL=$(CURDIR) clean; fi
endef

config: $(BR)/Makefile
	$(call fresh,$(BOUT),configs/openflip_defconfig)
	$(BRMAKE) openflip_defconfig
	python3 scripts/check-config.py configs/openflip_defconfig $(BOUT)/.config
lvgl: config $(LVGL)/CMakeLists.txt
	$(BRMAKE) toolchain
	cmake -S $(LVGL) -B $(LVOUT) -DCMAKE_TOOLCHAIN_FILE=$(BOUT)/host/share/buildroot/toolchainfile.cmake \
		-DCMAKE_BUILD_TYPE=MinSizeRel -DBUILD_SHARED_LIBS=OFF -DLV_BUILD_CONF_PATH=$(CURDIR)/native/lv_conf.h \
		-DCONFIG_LV_BUILD_EXAMPLES=OFF -DCONFIG_LV_BUILD_DEMOS=OFF -DCONFIG_LV_USE_THORVG_INTERNAL=OFF
	cmake --build $(LVOUT) --target lvgl -j$(JOBS)
shell: lvgl
	$(MAKE) -f scripts/native.mk WORK="$(WORK)" -j$(JOBS)
# Reads and draws pictures and documents for Files. See docs/media.md.
.PHONY: media
media: lvgl
	bash scripts/media-build.sh "$(WORK)" --fetch
	bash scripts/media-build.sh "$(WORK)" "$(WORK)/media"
# Talks to Signal and Telegram, for Messages. See docs/messages.md.
.PHONY: talk
talk: lvgl
	bash scripts/talk-build.sh "$(WORK)" --fetch
	bash scripts/talk-build.sh "$(WORK)" "$(WORK)/talk"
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
	cd out/frames && timeout 30s qemu-arm -cpu cortex-a7 -L $(BOUT)/staging $(OPENFLIP_NATIVE_BINARY)-test --frames
	node tests/frames.cjs
test:
	python3 -B tests/web-tools.py
	python3 -B tests/web-early.py
	python3 -B tests/find.py
	python3 -B tests/speed.py
	python3 -B tests/web/tool-host.py
	python3 -B tests/web/blocklist.py
	node tests/web/focus.cjs
	node tests/web/sites.cjs
	node tests/web/consent.cjs
	node tests/web/code.cjs
	node tests/web/uber.cjs
	node tests/web/trains.cjs
	node tests/web/youtube.cjs

# The same shell for the PC. Needs only a C compiler, CMake and libsystemd.
.PHONY: pc shots
PC := $(WORK)/pc
PC_SRC := $(wildcard native/*.c native/tools/*.c native/ui/*.c native/update/*.c) native/phone/fake.c native/phone/match.c native/talk/talk.c native/talk/fake.c native/hue/fake.c native/mail/fake.c native/spotify/fake.c native/device/fake.c \
          native/find/fake.c native/find/lines.c native/web/app.c native/media/kind.c
PC_SRC := $(filter-out native/wifi-%.c native/platform.c native/platform-alert.c native/update/service.c,$(PC_SRC))
$(PC)/lvgl/lib/liblvgl.a: native/lv_conf.h | $(LVGL)/CMakeLists.txt
	cmake -S $(LVGL) -B $(PC)/lvgl -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_SHARED_LIBS=OFF \
		-DLV_BUILD_CONF_PATH=$(CURDIR)/native/lv_conf.h -DCONFIG_LV_BUILD_EXAMPLES=OFF \
		-DCONFIG_LV_BUILD_DEMOS=OFF -DCONFIG_LV_USE_THORVG_INTERNAL=OFF
	cmake --build $(PC)/lvgl --target lvgl -j$(JOBS)
# Pictures and documents are made up. With MEDIA they are real: make shots
# MEDIA=1 STATE_DIRECTORY=folder, with Pictures and Documents in that folder.
PC_BIN := $(PC)/openflip-shell
PC_OUT := $(PC)/obj
ifdef MEDIA
PC_BIN := $(PC)/openflip-shell-media
PC_OUT := $(PC)/obj-media
PC_FLAGS := -DOPENFLIP_MEDIA
PC_SRC := $(filter-out native/media-test.c,$(PC_SRC)) native/media/view.c native/media/line.c native/media/play.c native/media/sound-fake.c native/media/files.c
export OPENFLIP_MEDIA := $(PC)/media/openflip-media
$(PC_BIN): | $(OPENFLIP_MEDIA)
$(OPENFLIP_MEDIA): $(wildcard native/media/*.[ch]) $(wildcard scripts/media-build.*)
	bash scripts/media-build.sh "$(WORK)" --fetch
	bash scripts/media-build.sh "$(WORK)" "$(@D)" cc -O1 -g -fsanitize=address
else
PC_SRC += native/media/fake.c native/media/play-fake.c
endif
PC_OBJ := $(patsubst native/%.c,$(PC_OUT)/%.o,$(PC_SRC))
$(PC)/web-tools.h: scripts/web-tools-header.py native/web/tools.json
	mkdir -p $(PC) && python3 $< > $@.tmp && mv $@.tmp $@
$(PC_OUT)/%.o: native/%.c Makefile $(PC)/web-tools.h | $(LVGL)/CMakeLists.txt
	@mkdir -p $(@D)
	$(CC) -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -DOPENFLIP_PC $(PC_FLAGS) -MMD -MP \
		-I$(LVGL) -I$(PC) -Inative -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE -c $< -o $@
-include $(PC_OBJ:.o=.d)
$(PC_BIN): $(PC_OBJ) $(PC)/lvgl/lib/liblvgl.a
	$(CC) -fsanitize=address,undefined $^ -lm -lsystemd -o $@
pc: $(PC_BIN)
	$< --self-test > $(PC)/self-test.log && tail -n 1 $(PC)/self-test.log
# The mail service against servers on this PC. docs/mail.md says what it needs.
.PHONY: mail-test
mail-test:
	python3 -B tests/mail/mail.py
# The Messages service without networks, and its calls between two of them. docs/messages.md says what it needs.
.PHONY: talk-test
talk-test:
	bash scripts/talk-build.sh --source
	cd native/talk/service && cargo test --locked
	sh tests/talk-link.sh
# The Spotify service against a made-up Spotify, and the sound of its player. docs/spotify.md says what it needs.
.PHONY: spotify-test
spotify-test:
	python3 -B tests/spotify/spotify.py
	sh tests/spotify/pulse.sh
# make shots KEYS='ok =tools' writes out/shots/tools.png
shots: $(PC_BIN)
	mkdir -p out/shots
	cd out/shots && rm -f *.rgb565 && $(PC_BIN) --keys $(KEYS)
	python3 scripts/frame-png.py out/shots
# The same screens in the browser. Needs only "pip install ziglang".
simulator:
	python3 scripts/simulator.py

# Keep the experimental browser and ICU out of the base runtime image.
.PHONY: web-source jsc jsc-test jsc-compare wpe wpe-sdk-config wpe-sdk wpe-runtime-base wpe-configure
WPE_PLAYBACK ?= 0
export WPE_PLAYBACK
WPE_SDK := $(WORK)/wpe-sdk
WPE_FRAGMENTS := configs/wpe-sdk.fragment
ifeq ($(WPE_PLAYBACK),1)
WPE_SDK := $(WORK)/wpe-sdk-playback
WPE_FRAGMENTS += configs/wpe-playback.fragment
WPE_MEDIA_PACKAGES := gst1-plugins-base gst1-plugins-good gst1-plugins-bad gst1-libav
else ifneq ($(WPE_PLAYBACK),0)
$(error WPE_PLAYBACK must be 0 or 1)
endif
wpe-sdk-config: $(BR)/Makefile
	mkdir -p "$(WPE_SDK)"
	grep -vE '^(BR2_ROOTFS_|BR2_TARGET_ROOTFS_)' configs/openflip_defconfig > "$(WPE_SDK)/sdk.defconfig"
	cat $(WPE_FRAGMENTS) >> "$(WPE_SDK)/sdk.defconfig"
	$(call fresh,$(WPE_SDK),$(WPE_SDK)/sdk.defconfig)
	$(MAKE) -C $(BR) O=$(WPE_SDK) BR2_EXTERNAL=$(CURDIR) BR2_DEFCONFIG=$(WPE_SDK)/sdk.defconfig defconfig
	python3 scripts/check-config.py "$(WPE_SDK)/sdk.defconfig" "$(WPE_SDK)/.config"
# Build the isolated dependency SDK without adding its packages to the phone.
# Package targets alone skip the staging symlink normally created by the image build.
wpe-sdk: wpe-sdk-config
	$(MAKE) -C $(BR) O=$(WPE_SDK) BR2_EXTERNAL=$(CURDIR) BR2_JLEVEL=$(JOBS) \
		host-ninja host-gperf host-unifdef host-ruby host-python3 host-libglib2 \
		bubblewrap xdg-dbus-proxy libseccomp ca-certificates glib-networking \
		icu harfbuzz freetype fontconfig woff2 jpeg libpng webp libavif lcms2 \
		libepoxy libdrm mesa3d wayland wayland-protocols libxkbcommon at-spi2-core \
		libgcrypt libsoup3 libtasn1 libxml2 libxslt sqlite zlib dejavu xkeyboard-config \
		$(WPE_MEDIA_PACKAGES) staging-finalize
	test -x "$(WPE_SDK)/target/usr/bin/bwrap" && test -x "$(WPE_SDK)/target/usr/bin/xdg-dbus-proxy"
	test -e "$(WPE_SDK)/staging/usr/lib/libwebpmux.so"
# Finalize only the SDK target, including the CA bundle and runtime modules.
# Keep the next stage (installing the custom WPE build) in a separate root.
wpe-runtime-base: wpe-sdk
	$(MAKE) -C $(BR) O=$(WPE_SDK) BR2_EXTERNAL=$(CURDIR) BR2_JLEVEL=$(JOBS) target-finalize
	python3 -B scripts/web-runtime-audit.py --base "$(WPE_SDK)/target"
web-source:
	python3 scripts/prepare-wpe.py "$(WORK)"
jsc: web-source config
	$(BRMAKE) icu-install-staging host-ninja host-gperf
	WORK="$(WORK)" bash scripts/engine.sh jsc
jsc-test: jsc
	WORK="$(WORK)" bash scripts/engine.sh test
jsc-compare: jsc-test
	WORK="$(WORK)" bash scripts/engine.sh compare
wpe: web-source
	WORK="$(WORK)" bash scripts/engine.sh wpe
wpe-configure: web-source
	WORK="$(WORK)" bash scripts/engine.sh wpe-configure

# Build RAM images offline. No targets here access USB or flash storage.
.PHONY: phone-trial phone-inventory phone-parity parity-kernel phone-firmware-copy
phone-firmware-copy: kernel frames
	bash scripts/phone-probe.sh "$(WORK)" --copy --readonly firmware
phone-trial: kernel frames
	bash scripts/phone-probe.sh "$(WORK)" --system --squashfs trial
phone-inventory: kernel frames
	bash scripts/phone-probe.sh "$(WORK)" --system --squashfs inventory
PARITY := $(WORK)/kernel-beatles
PARITY_SOURCE := $(WORK)/linux-beatles-6.18.71
parity-kernel: $(KERNEL)/Makefile
	python3 scripts/parity-source.py "$(KERNEL)" "$(PARITY_SOURCE)"
	mkdir -p "$(PARITY)"
	cat board/armv7/linux.config board/nokia-beatles/linux-6.18.fragment $(PANEL_FRAGMENT) > "$(PARITY)/requested.config"
	cp "$(PARITY)/requested.config" "$(PARITY)/.config"
	$(MAKE) -C $(PARITY_SOURCE) O=$(PARITY) ARCH=arm CROSS_COMPILE=$(CROSS_COMPILE) olddefconfig
	python3 scripts/check-config.py "$(PARITY)/requested.config" "$(PARITY)/.config"
	$(MAKE) -C $(PARITY_SOURCE) O=$(PARITY) ARCH=arm CROSS_COMPILE=$(CROSS_COMPILE) -j$(JOBS) zImage
phone-parity: parity-kernel frames
	bash scripts/phone-probe.sh "$(WORK)" --system --squashfs parity
.PHONY: phone-cover
phone-cover: PARITY := $(WORK)/kernel-beatles-cover
phone-cover: PANEL_FRAGMENT := board/nokia-beatles/cover-6.18.fragment
phone-cover: parity-kernel frames
	bash scripts/phone-probe.sh "$(WORK)" --system --squashfs cover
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

# The phone's own system, docs/image.md. WEB is the folder of scripts/web-layer.sh.
#   make release-set VERSION=1.0.0 WEB=...     what scripts/release-bundle.py signs
#   make ram-test WEB=...                      the same system for a RAM test over USB
# A release can make calls over Signal and Telegram. Their library takes 13 GB and an hour
# once, so a test only has them with CALLS=--calls. See scripts/webrtc-build.sh.
.PHONY: handset-kernel handset-programs release-set ram-test
# make hands VERSION=1.0.0 on to every make below. The kernel has a VERSION of its own.
ALONE := env -u MAKEFLAGS -u VERSION
HANDSET = $(ALONE) python3 -B scripts/handset-root.py --work "$(WORK)" --jobs $(JOBS) $(if $(WEB),--web "$(WEB)") $(CALLS)
handset-kernel:
	$(ALONE) python3 -B scripts/handset-kernel.py --work "$(WORK)" --jobs $(JOBS)
handset-programs:
	$(HANDSET) packages
	$(HANDSET) programs
release-set: CALLS = --calls
release-set: handset-kernel handset-programs
	@test -n "$(VERSION)" || { echo 'Give the version, such as VERSION=1.0.0-rc.1'; exit 2; }
	$(HANDSET) --version "$(VERSION)" set
ram-test: handset-kernel handset-programs
	$(HANDSET) --test set
	python3 -B scripts/phone-image.py --handset "$(WORK)/handset/set-test" out/nokia-beatles/handset
	python3 -B scripts/boot-ram.py --handset
	python3 -B scripts/send-root.py out/nokia-beatles/handset/root.squashfs
