#!/bin/sh
# dbus-run-session supplies a new, private bus in this disposable guest.
set -eu
socket="$XDG_RUNTIME_DIR/proxy"
xdg-dbus-proxy "$DBUS_SESSION_BUS_ADDRESS" "$socket" --filter \
    --own=org.openflip.Allowed --see=org.openflip.Filtered &
proxy=$!
trap 'kill "$proxy" 2>/dev/null || true; wait "$proxy" || true' EXIT
i=0
while [ ! -S "$socket" ]; do
    kill -0 "$proxy"
    i=$((i + 1))
    [ "$i" -lt 10 ]
    sleep 1
done
claim_name() {
    dbus-send --session --type=method_call --print-reply --reply-timeout=4000 \
        --dest=org.freedesktop.DBus /org/freedesktop/DBus \
        org.freedesktop.DBus.RequestName "string:$1" uint32:4
}
# Confirm a direct client can claim the test name before testing the filter.
claim_name org.openflip.Filtered | grep -q 'uint32 1'
export DBUS_SESSION_BUS_ADDRESS="unix:path=$socket"
claim_name org.openflip.Allowed | grep -q 'uint32 1'
if blocked=$(claim_name org.openflip.Filtered 2>&1); then exit 1; fi
echo "$blocked" | grep -q 'org.freedesktop.DBus.Error.AccessDenied' || {
    echo "OPENFLIP_PROXY_FAIL visible name: $blocked"; exit 1
}
if hidden=$(claim_name org.openflip.Hidden 2>&1); then exit 1; fi
echo "$hidden" | grep -Eq 'org.freedesktop.DBus.Error.(ServiceUnknown|NameHasNoOwner)' || {
    echo "OPENFLIP_PROXY_FAIL hidden name: $hidden"; exit 1
}
echo OPENFLIP_PROXY_OK
