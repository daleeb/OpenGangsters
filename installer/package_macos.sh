#!/usr/bin/env bash
# Builds the OpenGangsters macOS release: a clean universal Release build
# (Apple silicon and Intel), then a zip holding OpenGangsters.app.
#
# Usage (on a Mac, from any folder):  bash installer/package_macos.sh [--clean]
#
# Needs: Xcode 16+ command line tools, CMake 3.24+ and Ninja.
# Output: dist/OpenGangsters-<version>-macos.zip
#
# The app is signed ad hoc, not with an Apple Developer ID, so macOS asks the
# player to allow it the first time (see README).
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="$root/build_macos"
dist="$root/dist"
[ "${1:-}" = "--clean" ] && rm -rf "$build"
min_macos=11.0

# Version from the top-level project() call (its VERSION line).
version="$(sed -nE 's/^[[:space:]]+VERSION ([0-9.]+).*/\1/p' "$root/CMakeLists.txt" | head -1)"
[ -n "$version" ] || { echo "project VERSION not found in CMakeLists.txt"; exit 1; }

# SDL3 is always built here: a Homebrew copy would be for one processor only.
# The binaries carry only the bundle's rpaths (not the build tree's) and no
# build folder paths (__FILE__ / assert strings are made relative to the root).
cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64" \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=$min_macos \
      -DGOC_BUILD_TESTS=OFF -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON \
      -DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON \
      "-DCMAKE_C_FLAGS=-ffile-prefix-map=$root/=" \
      "-DCMAKE_CXX_FLAGS=-ffile-prefix-map=$root/=" \
      "-DCMAKE_OBJC_FLAGS=-ffile-prefix-map=$root/="
cmake --build "$build" --target OpenGangsters -- -k 0

name="OpenGangsters-$version-macos"
stage="$dist/$name"
app="$stage/OpenGangsters.app"
exe="$app/Contents/MacOS/OpenGangsters"
sdl="$app/Contents/Frameworks/libSDL3.0.dylib"
rm -rf "$stage" "$dist/$name.zip"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Frameworks" "$app/Contents/Resources"
cp "$build/bin/OpenGangsters" "$exe"
cp -L "$build/bin/libSDL3.0.dylib" "$sdl"
cp "$root/installer/icon.icns" "$app/Contents/Resources/OpenGangsters.icns"
sed -e "s/@VERSION@/$version/g" -e "s/@MIN_MACOS@/$min_macos/g" \
    "$root/installer/Info.plist.in" > "$app/Contents/Info.plist"
plutil -lint "$app/Contents/Info.plist"
strip -x "$exe" "$sdl"
cp "$root/README.md" "$root/THIRD_PARTY_NOTICES.md" "$stage/"
if [ -f "$root/LICENSE" ]; then cp "$root/LICENSE" "$stage/"; fi

# Both programs must hold both processors' code.
for f in "$exe" "$sdl"; do
    archs="$(lipo -archs "$f")"
    for a in arm64 x86_64; do
        case " $archs " in *" $a "*) ;; *) echo "$f has no $a code ($archs)"; exit 1 ;; esac
    done
done
# The game must load SDL3 from its own bundle, and nothing else from outside macOS.
loads="$(otool -l "$exe")"
case "$loads" in *"@executable_path/../Frameworks"*) ;; *)
    echo "OpenGangsters has no Frameworks rpath; it would not find SDL3"; exit 1 ;; esac
outside="$(otool -L "$exe" "$sdl" | grep -E '^[[:space:]]' | awk '{print $1}' |
           grep -vE '^(/usr/lib/|/System/Library/|@rpath/libSDL3\.0\.dylib$)' || true)"
[ -z "$outside" ] || { echo "libraries from outside macOS: $outside"; exit 1; }
if grep -aq "$root" "$exe" "$sdl"; then
    echo "the binaries still name the build folder ($root)"; exit 1
fi

# Apple silicon runs signed code only; "-" is the ad hoc signature. Stripping
# drops the linker's own, so this comes last, inner file first.
codesign --force --sign - "$sdl"
codesign --force --sign - "$app"
codesign --verify --deep --strict --verbose=2 "$app"

ditto -c -k --keepParent "$stage" "$dist/$name.zip"
shasum -a 256 "$dist/$name.zip"
echo "Built $dist/$name.zip"
