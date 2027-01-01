# Only the read-only image gets a volatile /var. Leave the ext4 guest intact.
define OPENFLIP_SQUASHFS_FSTAB
	echo '/dev/root / squashfs ro 0 0' > $(TARGET_DIR)/etc/fstab
	echo 'tmpfs /var tmpfs nosuid,nodev,mode=0755,size=32M 0 0' >> $(TARGET_DIR)/etc/fstab
endef
ROOTFS_SQUASHFS_PRE_GEN_HOOKS += OPENFLIP_SQUASHFS_FSTAB
