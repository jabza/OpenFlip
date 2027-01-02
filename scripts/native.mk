# Invoked after SDK/LVGL preparation. Rebuild only changed translation units.
SHELL := /bin/bash
.DEFAULT_GOAL := shell
.DELETE_ON_ERROR:
OBJ := $(WORK)/native-obj
LVGL := $(WORK)/lvgl-9.4.0
LIB := $(WORK)/lvgl-arm/lib/liblvgl.a
CC := $(WORK)/rootfs/host/bin/arm-linux-gcc
SYSTEMD := $(WORK)/rootfs/staging/usr/lib/libsystemd.so
SQLITE := $(WORK)/rootfs/staging/usr/lib/libsqlite3.so
ALSA := $(WORK)/rootfs/staging/usr/lib/libasound.so
CURL := $(WORK)/rootfs/staging/usr/lib/libcurl.so
CRYPTO := $(WORK)/rootfs/staging/usr/lib/libcrypto.so
ICAL := $(WORK)/rootfs/staging/usr/lib/libical.so
EXPAT := $(WORK)/rootfs/staging/usr/lib/libexpat.so
PHONE := $(WORK)/openflip-phone
FIND := $(WORK)/openflip-find
# The same screens make two programs. The one for the phone talks to its services.
# The test program simulates them, so it also runs in the emulator.
TEST := $(OPENFLIP_NATIVE_BINARY)-test
REAL := native/platform.c native/platform-alert.c native/phone/link.c native/phone/records.c native/talk/talk.c native/talk/link.c native/hue/bluez.c native/device/client.c native/find/client.c native/media/view.c native/media/line.c native/media/play.c native/media/sound.c native/media/files.c native/mail/link.c native/mail/store.c native/spotify/link.c
FAKE := $(wildcard native/*-test.c) native/platform-fake.c native/phone/fake.c native/talk/talk.c native/talk/fake.c native/hue/fake.c native/device/fake.c native/find/fake.c native/media/fake.c native/media/play-fake.c native/mail/fake.c native/spotify/fake.c
SRC := $(filter-out native/wifi-%.c native/platform%.c native/%-test.c,$(wildcard native/*.c)) \
       $(wildcard native/tools/*.c native/ui/*.c) native/phone/match.c native/find/lines.c native/web/app.c native/media/kind.c \
       native/update/client.c native/update/fake.c native/update/label.c
FLAGS := -std=c11 -D_FILE_OFFSET_BITS=64 -Wall -Wextra -Werror -Os -I$(LVGL) -I$(WORK) -Inative \
         -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE
ifeq ($(WEB_RAM),1)
SRC += native/probe/voltage.c
FLAGS += -DOPENFLIP_WEB_RAM
$(OBJ)/probe/voltage.o: | $(OBJ)/probe
endif
# The kernel's own cover driver. Without it the shell uses the lab kernel's debugfs.
ifeq ($(COVER_DRIVER),1)
FLAGS += -DOPENFLIP_COVER_DRIVER=1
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
REAL_OBJS := $(patsubst native/%.c,$(OBJ)/%.o,$(REAL))
FAKE_OBJS := $(patsubst native/%.c,$(OBJ)/%.o,$(FAKE))
# The phone service is a program of its own. It shares two files with the shell.
PHONE_SRC := $(addprefix native/phone/,status.c calls.c texts.c store.c data.c device.c records.c match.c provider.c)
PHONE_OBJS := $(patsubst native/%.c,$(OBJ)/%.o,$(PHONE_SRC))

.PHONY: shell
shell: $(OPENFLIP_NATIVE_BINARY) $(TEST) $(PHONE) $(FIND)

# Only the real one makes a sound, on a thread of its own.
$(OPENFLIP_NATIVE_BINARY): $(REAL_OBJS) $(ALSA)
$(OPENFLIP_NATIVE_BINARY): SOUND := -lasound -pthread
$(OBJ)/platform-alert.o: $(ALSA) $(SYSTEMD)
$(TEST): $(FAKE_OBJS)
$(OPENFLIP_NATIVE_BINARY) $(TEST): $(OBJS) $(LIB) $(SYSTEMD) $(SQLITE) $(QR_LIB)
	$(CC) -s $(filter %.o,$^) $(LIB) $(QR_LIB) $(THREADS) $(SOUND) -lm -lsystemd -lsqlite3 -o $@

$(PHONE): $(PHONE_OBJS) $(SYSTEMD) $(SQLITE)
	$(CC) -s $(PHONE_OBJS) -lsystemd -lsqlite3 -o $@

# Looks up places and articles for the shell, one question at a time.
$(FIND): $(OBJ)/find/service.o
	$(CC) -s $< -lm -o $@

# The mail service too. Its program and what it links to only matter while it runs.
MAIL := $(WORK)/openflip-mail
MAIL_OBJS := $(addprefix $(OBJ)/mail/,change.o dav.o find.o ics.o imap.o mime.o service.o smtp.o store.o sync.o web.o wire.o)
.PHONY: mail
mail: $(MAIL)
$(MAIL): $(MAIL_OBJS) $(SYSTEMD) $(SQLITE) $(CURL) $(ICAL) $(EXPAT)
	$(CC) -s $(MAIL_OBJS) -pthread -lsystemd -lsqlite3 -lcurl -lical -lexpat -o $@

# Spotify's service, and the small libpulse that its player finds on the phone.
SPOTIFY := $(WORK)/openflip-spotify
PULSE := $(WORK)/libpulse.so.0
SPOTIFY_OBJS := $(addprefix $(OBJ)/spotify/,build.o json.o library.o net.o player.o service.o setup.o web.o)
.PHONY: spotify
spotify: $(SPOTIFY) $(PULSE)
$(SPOTIFY): $(SPOTIFY_OBJS) $(SYSTEMD) $(CURL) $(CRYPTO)
	$(CC) -s $(SPOTIFY_OBJS) -lsystemd -lcurl -lcrypto -o $@
# The player counts time in 64 bits, and so does all it shares with this.
$(PULSE): native/spotify/pulse.c native/spotify/resample.c native/spotify/pulse-abi.h native/spotify/resample.h scripts/native.mk $(ALSA)
	$(CC) -s -std=gnu11 -O2 -Wall -Wextra -Werror -D_TIME_BITS=64 -D_FILE_OFFSET_BITS=64 -shared -fPIC -fvisibility=hidden \
	    -Wl,-soname,libpulse.so.0 $(filter %.c,$^) -lasound -lm -pthread -o $@

# A fresh Buildroot toolchain alone does not install their headers or libraries.
# One recipe for all, since two Buildroot runs at a time would collide.
$(SYSTEMD) $(SQLITE) $(ALSA) &:
	$(MAKE) -C "$(WORK)/rootfs" systemd sqlite alsa-lib staging-finalize
# Only the services for mail and Spotify need these, and they wait for the ones above.
$(CURL) $(CRYPTO) $(ICAL) $(EXPAT) &: | $(SYSTEMD) $(SQLITE) $(ALSA)
	$(MAKE) -C "$(WORK)/rootfs" libcurl openssl libical expat staging-finalize

$(WORK)/web-tools.h: scripts/web-tools-header.py native/web/tools.json
	python3 $< > $@.tmp && mv $@.tmp $@

$(OBJ) $(OBJ)/find $(OBJ)/talk $(OBJ)/hue $(OBJ)/mail $(OBJ)/media $(OBJ)/phone $(OBJ)/probe $(OBJ)/qr $(OBJ)/spotify $(OBJ)/tools $(OBJ)/ui $(OBJ)/update $(OBJ)/web:
	mkdir -p "$@"

$(OBJ)/web/app.o: | $(OBJ)/web
$(OBJ)/shell.o $(OBJ)/tools.o: $(WORK)/web-tools.h
$(patsubst native/%.c,$(OBJ)/%.o,$(wildcard native/ui/*.c)): | $(OBJ)/ui
$(patsubst native/%.c,$(OBJ)/%.o,$(wildcard native/phone/*.c)): $(SYSTEMD) $(SQLITE) | $(OBJ)/phone
$(patsubst native/%.c,$(OBJ)/%.o,$(wildcard native/mail/*.c)): $(SYSTEMD) $(SQLITE) | $(OBJ)/mail
$(filter-out %/store.o,$(MAIL_OBJS)): $(CURL) $(ICAL) $(EXPAT)
$(patsubst native/%.c,$(OBJ)/%.o,$(wildcard native/spotify/*.c)): $(SYSTEMD) | $(OBJ)/spotify
$(SPOTIFY_OBJS): $(CURL) $(CRYPTO)
$(patsubst native/%.c,$(OBJ)/%.o,$(wildcard native/find/*.c)): | $(OBJ)/find
$(OBJ)/hue/bluez.o $(OBJ)/hue/fake.o: $(SYSTEMD) | $(OBJ)/hue
$(patsubst native/%.c,$(OBJ)/%.o,$(wildcard native/media/*.c)): | $(OBJ)/media
$(OBJ)/talk/link.o $(OBJ)/talk/fake.o: $(SQLITE) | $(OBJ)/talk
$(OBJ)/update/client.o $(OBJ)/update/fake.o $(OBJ)/update/label.o: $(SYSTEMD) | $(OBJ)/update
$(patsubst native/%.c,$(OBJ)/%.o,$(wildcard native/tools/*.c)): | $(OBJ)/tools
$(OBJ)/%.o: native/%.c scripts/native.mk $(CC) $(WORK)/rootfs/host/share/buildroot/toolchainfile.cmake | $(OBJ)
	$(CC) $(FLAGS) -MMD -MP -c $< -o $@

-include $(OBJ)/find/service.d $(OBJS:.o=.d) $(REAL_OBJS:.o=.d) $(FAKE_OBJS:.o=.d) $(PHONE_OBJS:.o=.d) $(MAIL_OBJS:.o=.d) $(SPOTIFY_OBJS:.o=.d)

# ---- openflip-device: the service and its command, one binary ----
# make -f scripts/native.mk device WORK=... builds $(WORK)/openflip-device.
# The shell and openflip-phone link $(OBJ)/device/client.o. A build without a
# system bus compiles native/device/client-stub.c instead.
DEVICE_OBJS := $(addprefix $(OBJ)/device/,main.o cli.o state.o battery.o lights.o power.o \
                 storage.o audio.o radio.o wifi.o bluetooth.o vpn.o location.o netlink.o)

.PHONY: device
device: $(WORK)/openflip-device

$(WORK)/openflip-device: $(DEVICE_OBJS) $(SYSTEMD) $(ALSA)
	$(CC) -s $(DEVICE_OBJS) -lasound -lm -lsystemd -o $@

$(OBJ)/device/audio.o: $(ALSA)
$(DEVICE_OBJS) $(OBJ)/device/client.o $(OBJ)/device/fake.o: $(SYSTEMD) | $(OBJ)/device
$(OBJ)/device:
	mkdir -p "$@"

-include $(DEVICE_OBJS:.o=.d) $(OBJ)/device/client.d
