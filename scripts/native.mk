# Invoked after SDK/LVGL preparation. Rebuild only changed translation units.
SHELL := /bin/bash
.DEFAULT_GOAL := shell
.DELETE_ON_ERROR:
OBJ := $(WORK)/native-obj
LVGL := $(WORK)/lvgl-9.4.0
LIB := $(WORK)/lvgl-arm/lib/liblvgl.a
CC := $(WORK)/rootfs/host/bin/arm-linux-gcc
SYSTEMD := $(WORK)/rootfs/staging/usr/lib/libsystemd.so
SRC := native/shell.c native/handset.c native/cover.c native/power.c native/phone/client.c \
       $(wildcard native/vt323_*.c native/ink_*.c)
FLAGS := -std=c11 -Wall -Wextra -Werror -Os -I$(LVGL) -I$(WORK) -Inative \
         -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE
ifeq ($(WEB_RAM),1)
SRC += native/probe/voltage.c
FLAGS += -DOPENFLIP_WEB_RAM
$(OBJ)/probe/voltage.o: | $(OBJ)/probe
endif
ifeq ($(WIFI_SETUP),1)
SRC += native/wifi-setup.c native/wifi-scan.c native/wifi-join.c
SRC += native/qr/camera.c native/qr/decoder.c
QR := $(WORK)/qr
FLAGS += -DOPENFLIP_WIFI -I$(QR) -pthread
THREADS := -pthread
QR_LIB := $(QR)/libquirc.a
$(OBJ)/qr/camera.o $(OBJ)/qr/decoder.o: $(QR_LIB) | $(OBJ)/qr
$(QR_LIB): scripts/qr-build.sh
	bash $< "$(realpath $(WORK)/rootfs)/.." "$(QR)"
$(OBJ)/wifi-setup.o: $(WORK)/brand.h
endif
OBJS := $(patsubst native/%.c,$(OBJ)/%.o,$(SRC))

.PHONY: shell
shell: $(OPENFLIP_NATIVE_BINARY)

$(OPENFLIP_NATIVE_BINARY): $(OBJS) $(LIB) $(SYSTEMD) $(QR_LIB)
	$(CC) -s $(OBJS) $(LIB) $(QR_LIB) $(THREADS) -lm -lsystemd -o $@

# A fresh Buildroot toolchain alone does not install sd-bus headers or libraries.
$(SYSTEMD):
	$(MAKE) -C "$(WORK)/rootfs" systemd

$(WORK)/brand.h: scripts/brand-header.py simulator/brand.js
	python3 $< > $@.tmp && mv $@.tmp $@

$(WORK)/web-tools.h: scripts/web-tools-header.py simulator/web-tools.js
	python3 $< > $@.tmp && mv $@.tmp $@

$(OBJ) $(OBJ)/phone $(OBJ)/probe $(OBJ)/qr:
	mkdir -p "$@"

$(OBJ)/shell.o: $(WORK)/brand.h $(WORK)/web-tools.h
$(OBJ)/phone/client.o: $(SYSTEMD) | $(OBJ)/phone
$(OBJ)/%.o: native/%.c scripts/native.mk $(CC) $(WORK)/rootfs/host/share/buildroot/toolchainfile.cmake | $(OBJ)
	$(CC) $(FLAGS) -MMD -MP -c $< -o $@

-include $(OBJS:.o=.d)

# ---- openflip-device: the service and its command, one binary ----
# make -f scripts/native.mk device WORK=... builds $(WORK)/openflip-device.
# The shell and openflip-phone link $(OBJ)/device/client.o. A build without a
# system bus compiles native/device/client-stub.c instead.
ALSA := $(WORK)/rootfs/staging/usr/lib/libasound.so
DEVICE_OBJS := $(addprefix $(OBJ)/device/,main.o cli.o state.o battery.o lights.o power.o \
                 storage.o audio.o radio.o wifi.o bluetooth.o vpn.o location.o netlink.o)

.PHONY: device
device: $(WORK)/openflip-device

$(WORK)/openflip-device: $(DEVICE_OBJS) $(SYSTEMD) $(ALSA)
	$(CC) -s $(DEVICE_OBJS) -lasound -lm -lsystemd -o $@

$(ALSA):
	$(MAKE) -C "$(WORK)/rootfs" alsa-lib

$(OBJ)/device/audio.o: $(ALSA)
$(DEVICE_OBJS) $(OBJ)/device/client.o: $(SYSTEMD) | $(OBJ)/device
$(OBJ)/device:
	mkdir -p "$@"

-include $(DEVICE_OBJS:.o=.d) $(OBJ)/device/client.d
