#!/bin/bash
# Builds the Flatpak here, without installing it, as the Store's build does: with a first module that unpacks the RPMs
# in ../.build/porthole-deps/rpms. Run it with: flatpak run org.flatpak.Builder --run <dir> <manifest> org.orbylis.Porthole
set -euo pipefail
here=$(dirname "$(readlink -f "$0")")
root=$(dirname "$here")
deps=$root/.build/porthole-deps
manifest=$here/.local-manifest.yml

module="  - name: rpm-bundle
    buildsystem: simple
    build-commands:
      - bash unpack.sh
      - cp -L extra/*.so.* /app/lib/
    sources:
      - type: file
        path: $root/flatpak-remote/apps/rpm-bundles/org.orbylis.Porthole.sh
        dest-filename: unpack.sh"
for rpm in "$deps"/rpms/*.rpm; do
    module+="
      - type: file
        path: $rpm"
done
# Libraries the Store's build fetches as packages; here they are taken from where build.sh has them
for lib in liburiparser.so.1 libfuse3.so.4 libsso-mib.so.0; do
    module+="
      - type: file
        path: $deps/root/usr/lib64/$lib
        dest: extra"
done
MODULE=$module awk '{ print } /^modules:/ { print ENVIRON["MODULE"] }' "$here/org.orbylis.Porthole.yml" > "$manifest"

cd "$here"
exec flatpak run org.flatpak.Builder --force-clean --disable-rofiles-fuse --state-dir="$root/.build/porthole-flatpak-state" \
    "$root/.build/porthole-flatpak" "$manifest"
