#!/bin/sh
# The ordinary fixture still handles DNS and confirms a final TCP exchange.
set -eu
case "$1" in
    fixture)
        openflip-net-tls fixture &
        tls_pid=$!
        openflip-net-pair fixture
        wait "$tls_pid"
        ;;
    client)
        openflip-net-tls client
        openflip-net-pair client
        ;;
    *) exit 2 ;;
esac
