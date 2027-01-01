# Invoked after SDK/LVGL preparation. Rebuild only changed translation units.
SHELL := /bin/bash
.DEFAULT_GOAL := shell
.DELETE_ON_ERROR:
OBJ := $(WORK)/native-obj
LVGL := $(WORK)/lvgl-9.4.0
LIB := $(WORK)/lvgl-arm/lib/liblvgl.a
CC := $(WORK)/rootfs/host/bin/arm-linux-gcc
SYSTEMD := $(WORK)/rootfs/staging/usr/lib/libsystemd.so
SRC := $(filter-out native/wifi-%.c,$(wildcard native/*.c)) $(wildcard native/tools/*.c native/ui/*.c) native/phone/client.c native/web/app.c \
       native/update/client.c native/update/fake.c native/update/label.c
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
endif
OBJS := $(patsubst native/%.c,$(OBJ)/%.o,$(SRC))

.PHONY: shell
shell: $(OPENFLIP_NATIVE_BINARY)

$(OPENFLIP_NATIVE_BINARY): $(OBJS) $(LIB) $(SYSTEMD) $(QR_LIB)
	$(CC) -s $(OBJS) $(LIB) $(QR_LIB) $(THREADS) -lm -lsystemd -o $@

# A fresh Buildroot toolchain alone does not install sd-bus headers or libraries.
$(SYSTEMD):
	$(MAKE) -C "$(WORK)/rootfs" systemd

$(WORK)/web-tools.h: scripts/web-tools-header.py native/web/tools.json
	python3 $< > $@.tmp && mv $@.tmp $@

$(OBJ) $(OBJ)/phone $(OBJ)/probe $(OBJ)/qr $(OBJ)/tools $(OBJ)/ui $(OBJ)/update $(OBJ)/web:
	mkdir -p "$@"

$(OBJ)/web/app.o: | $(OBJ)/web
$(OBJ)/shell.o $(OBJ)/tools.o: $(WORK)/web-tools.h
$(patsubst native/%.c,$(OBJ)/%.o,$(wildcard native/ui/*.c)): | $(OBJ)/ui
$(OBJ)/phone/client.o: $(SYSTEMD) | $(OBJ)/phone
$(OBJ)/update/client.o $(OBJ)/update/fake.o $(OBJ)/update/label.o: $(SYSTEMD) | $(OBJ)/update
$(patsubst native/%.c,$(OBJ)/%.o,$(wildcard native/tools/*.c)): | $(OBJ)/tools
$(OBJ)/%.o: native/%.c scripts/native.mk $(CC) $(WORK)/rootfs/host/share/buildroot/toolchainfile.cmake | $(OBJ)
	$(CC) $(FLAGS) -MMD -MP -c $< -o $@

-include $(OBJS:.o=.d)
