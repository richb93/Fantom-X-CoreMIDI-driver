#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
root="$PWD"
mkdir -p build
if [ -n "${LIBUSB_SRC:-}" ]; then
    src=$(cd "$LIBUSB_SRC" && pwd)
    if [ ! -x "$src/configure" ] || [ ! -f "$src/libusb/libusb.h" ]; then
        echo "LIBUSB_SRC must point to an extracted libusb release with configure." >&2
        exit 1
    fi
    # Rebuild overrides from scratch, including local edits to the same source.
    custom=$(mktemp -d "$root/build/custom.XXXXXXXX")
    trap 'rm -rf "$custom"' EXIT
    base="$custom"
else
    archive=third_party/libusb-1.0.29.tar.bz2
    echo "5977fc950f8d1395ccea9bd48c06b3f808fd3c2c961b44b0c2e6e29fc3a70a85  $archive" | shasum -a 256 -c -
    tar -xjf "$archive" -C build
    src="$root/build/libusb-1.0.29"
    base="$root/build"
fi
slices=()
release=$(cat VERSION)
for arch in ${ARCHS:?Run make from the repository root}; do
    version=10.15
    host=x86_64
    if [ "$arch" = arm64 ]; then version=11.0; host=aarch64; fi
    flags="-arch $arch -mmacosx-version-min=$version -O2 -fvisibility=hidden"
    dir="$base/$arch"
    mkdir -p "$dir"
    if [ ! -f "$dir/libusb/.libs/libusb-1.0.a" ]; then
        echo "Building libusb for $arch"
        (
          set -e
          cd "$dir"
          # Some build sandboxes restrict libtool's kern.argmax query.
          export lt_cv_sys_max_cmd_len=65536
          CC=clang CFLAGS="$flags" LDFLAGS="$flags" "$src/configure" --host="$host-apple-darwin" --build="$("$src/config.guess")" --disable-shared --enable-static || exit 1
          make -j4 -C libusb
        ) > "$dir/build.log" 2>&1 || {
            tail -40 "$dir/build.log" >&2
            exit 1
        }
    fi
    clang++ $flags -std=c++17 -Wall -Wextra -Wno-deprecated-declarations -I"$src/libusb" -bundle driver/driver.cpp "$dir/libusb/.libs/libusb-1.0.a" -framework Security -framework IOKit -framework CoreFoundation -framework CoreMIDI -Wl,-exported_symbol,_FantomFactory -o "$dir/FantomX"
    slices+=("$dir/FantomX")
done
bundle=build/Fantom-X.plugin
mkdir -p "$bundle/Contents/MacOS"
sed "s/@VERSION@/$release/g" driver/Info.plist > "$bundle/Contents/Info.plist"
binary="$bundle/Contents/MacOS/FantomX"
if [ "${#slices[@]}" -eq 1 ]; then
    cp "${slices[0]}" "$binary"
else
    lipo -create "${slices[@]}" -output "$binary"
fi
codesign --force -s - "$bundle"
codesign --verify --strict --all-architectures "$bundle"
