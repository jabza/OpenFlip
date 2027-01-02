################################################################################
#
# geoclue
#
################################################################################

GEOCLUE_VERSION = 2.8.2
GEOCLUE_SOURCE = geoclue-$(GEOCLUE_VERSION).tar.gz
GEOCLUE_SITE = https://gitlab.freedesktop.org/geoclue/geoclue/-/archive/$(GEOCLUE_VERSION)
GEOCLUE_LICENSE = GPL-2.0+ (service), LGPL-2.1+ (D-Bus interfaces)
GEOCLUE_LICENSE_FILES = COPYING COPYING.LIB
GEOCLUE_DEPENDENCIES = host-pkgconf avahi json-glib libglib2 libsoup3 modem-manager \
	$(TARGET_NLS_DEPENDENCIES)
GEOCLUE_LDFLAGS = $(TARGET_LDFLAGS) $(TARGET_NLS_LIBS)

# The service alone. Nothing of it asks the internet by itself: where it asks
# is in its settings, and openflip-device writes those. See docs/connectivity.md.
# Avahi is only linked. Without its service there are no receivers on the network.
GEOCLUE_CONF_OPTS = \
	-Dlibgeoclue=false \
	-Dintrospection=false \
	-Dvapi=false \
	-Dgtk-doc=false \
	-Ddemo-agent=false \
	-Dwifi-source=true \
	-D3g-source=true \
	-Dnmea-source=true \
	-Dcdma-source=false \
	-Dmodem-gps-source=false \
	-Dstatic-source=false \
	-Dip-source=false \
	-Dcompass=false \
	-Ddbus-srv-user=geoclue \
	-Ddefault-wifi-url= \
	-Ddefault-wifi-submit-url= \
	-Dsystemd-system-unit-dir=/usr/lib/systemd/system

define GEOCLUE_USERS
	geoclue -1 geoclue -1 * - - - Location service
endef

$(eval $(meson-package))
