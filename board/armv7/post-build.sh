#!/bin/sh
set -eu
target=$1
install -m 0755 "$OPENFLIP_NATIVE_BINARY" "$target/usr/bin/openflip-shell"
install -D -m 0644 "$(dirname "$0")/../../simulator/fonts/OFL.txt" "$target/usr/share/licenses/openflip/VT323.txt"
install -D -m 0644 "$(dirname "$0")/../../native/ui/LICENSES.md" "$target/usr/share/licenses/openflip/Fonts-and-icons.md"
install -D -m 0644 "$(dirname "$OPENFLIP_NATIVE_BINARY")/lvgl-9.4.0/LICENCE.txt" "$target/usr/share/licenses/openflip/LVGL.txt"
install -D -m 0644 "$(dirname "$0")/../../simulator/GPL-3.0.txt" "$target/usr/share/licenses/openflip/GPL-3.0.txt"
units="$target/usr/lib/systemd/system"
mkdir -p "$units/multi-user.target.wants"
for service in openflip-hardware openflip-smoke; do
    # Windows checkouts may present every overlay file as executable.
    chmod 0644 "$units/$service.service"
    ln -sfn "../$service.service" "$units/multi-user.target.wants/$service.service"
done
chmod 0644 "$target/usr/libexec/openflip/"*.sh
