#!/bin/bash
# Builds and tests in the Orbylis SDK, with the RDP and VNC libraries unpacked in ../.build/porthole-deps
set -e
here=$(dirname "$(readlink -f "$0")")
root=$(dirname "$here")
deps=$root/.build/porthole-deps
# The packages' pkg-config files name /usr: point them at where they were unpacked
mkdir -p "$deps/pkgconfig"
for pc in "$deps"/root/usr/lib64/pkgconfig/*.pc; do
    sed -e "s|=/usr|=$deps/root/usr|g" -e "s|^prefix=\${pcfiledir}/../..|prefix=$deps/root/usr|" "$pc" > "$deps/pkgconfig/$(basename "$pc")"
done
exec flatpak run --command=bash --env=PORTHOLE_STREAM_TEST_PORT="$PORTHOLE_STREAM_TEST_PORT" --env=PORTHOLE_STREAM_TEST_CODE_FILE="$PORTHOLE_STREAM_TEST_CODE_FILE" --socket=wayland --socket=pulseaudio --env=PORTHOLE_RDP_TEST_PORT="$PORTHOLE_RDP_TEST_PORT" --env=PORTHOLE_RDP_TEST_USER="$PORTHOLE_RDP_TEST_USER" --env=PORTHOLE_RDP_TEST_PASSWORD_FILE="$PORTHOLE_RDP_TEST_PASSWORD_FILE" --device=dri --share=network --filesystem="$root" org.orbylis.Sdk//27.0 -c "
    export PKG_CONFIG_PATH='$deps/pkgconfig' LD_LIBRARY_PATH='$deps/root/usr/lib64'
    cd '$here'
    [ -d ../.build/porthole-build ] || meson setup ../.build/porthole-build
    ninja -C ../.build/porthole-build && meson test -C ../.build/porthole-build --print-errorlogs
"
