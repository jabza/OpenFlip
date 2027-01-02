# Packages that Buildroot doesn't have.
include $(sort $(wildcard $(BR2_EXTERNAL_OPENFLIP_PATH)/package/*/*.mk))

# Only the read-only image gets a volatile /var. Leave the ext4 guest intact.
define OPENFLIP_SQUASHFS_FSTAB
	echo '/dev/root / squashfs ro 0 0' > $(TARGET_DIR)/etc/fstab
	echo 'tmpfs /var tmpfs nosuid,nodev,mode=0755,size=32M 0 0' >> $(TARGET_DIR)/etc/fstab
endef
ROOTFS_SQUASHFS_PRE_GEN_HOOKS += OPENFLIP_SQUASHFS_FSTAB

# Read the certificates from their one file. Through p11-kit every browser start
# took them apart more slowly, twice.
GNUTLS_CONF_OPTS += --without-p11-kit --with-default-trust-store-pkcs11= \
	--with-default-trust-store-file=/etc/ssl/certs/ca-certificates.crt
# GnuTLS alone: some sites refuse the browser when it connects through OpenSSL.
GLIB_NETWORKING_CONF_OPTS += -Dopenssl=disabled -Dtests=false
