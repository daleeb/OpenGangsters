#!/usr/bin/env bash
# Builds the OpenGangsters Linux release: a clean Release build, then a
# tarball holding the game, SDL3 and an installed.ini.
#
# Usage (from any folder):  bash installer/package_linux.sh [--clean]
#
# Needs: GCC 13+ (or Clang 17+), CMake 3.20+, Ninja, and SDL3's build
# dependencies (X11, Wayland, ALSA / PulseAudio / PipeWire headers).
# Output: dist/OpenGangsters-<version>-linux-x86_64.tar.gz
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="$root/build_linux"
dist="$root/dist"
[ "${1:-}" = "--clean" ] && rm -rf "$build"

# Version from the top-level project() call (its VERSION line).
version="$(grep -oE '^\s+VERSION [0-9.]+' "$root/CMakeLists.txt" | head -1 | awk '{print $2}')"
[ -n "$version" ] || { echo "project VERSION not found in CMakeLists.txt"; exit 1; }

# The binaries carry only the $ORIGIN rpath (not the build tree's) and no build
# folder paths (__FILE__ / assert strings are made relative to the source root).
cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DGOC_MULTIPLAYER=OFF -DGOC_BUILD_TESTS=OFF -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON \
      "-DCMAKE_C_FLAGS=-ffile-prefix-map=$root/=" \
      "-DCMAKE_CXX_FLAGS=-ffile-prefix-map=$root/="
cmake --build "$build" --target OpenGangsters

name="OpenGangsters-$version-linux-x86_64"
stage="$dist/$name"
rm -rf "$stage"; mkdir -p "$stage"
cp "$build/bin/OpenGangsters" "$stage/"
cp -P "$build"/bin/libSDL3.so* "$stage/"
strip --strip-unneeded "$stage/OpenGangsters" "$stage"/libSDL3.so.*.*.* 2>/dev/null || true
# installed.ini with no GameRoot: saves and settings go to
# ~/.local/share/OpenGangsters and the game folder is looked up (see README).
printf 'GameRoot=\n' > "$stage/installed.ini"
cp "$root/README.md" "$root/THIRD_PARTY_NOTICES.md" "$stage/"
[ -f "$root/LICENSE" ] && cp "$root/LICENSE" "$stage/"

# The game must load SDL3 from beside itself.
if ! readelf -d "$stage/OpenGangsters" | grep -qE 'R(UN)?PATH.*\$ORIGIN'; then
    echo "OpenGangsters has no \$ORIGIN rpath; it would not find libSDL3 beside it"; exit 1
fi
if grep -aq "$root" "$stage/OpenGangsters" "$stage"/libSDL3.so.*.*.*; then
    echo "the binaries still name the build folder ($root)"; exit 1
fi

tar -C "$dist" -czf "$dist/$name.tar.gz" "$name"
sha256sum "$dist/$name.tar.gz"
echo "Built $dist/$name.tar.gz"
