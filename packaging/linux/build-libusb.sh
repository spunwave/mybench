#!/bin/sh
# Build libusb from its release tarball for the AppImage (packaging/linux/appimage/build-appimage.sh):
# the version the macOS and Windows packages ship, unmodified, whatever the build distribution has.
# Needs a C compiler, make and libudev's headers (libudev-dev).
#
#   packaging/linux/build-libusb.sh <install-prefix>
#
# Leaves <prefix>/lib/libusb-1.0.so.0 and the licence, <prefix>/share/doc/libusb/COPYING (LGPL-2.1).
set -eu
prefix=${1:?usage: build-libusb.sh <install-prefix>}
version=1.0.30
sha256=fea36f34f9156400209595e300840767ab1a385ede1dc7ee893015aea9c6dbaf

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
curl -fsSL -o "$work/libusb.tar.bz2" \
    "https://github.com/libusb/libusb/releases/download/v$version/libusb-$version.tar.bz2"
echo "$sha256  $work/libusb.tar.bz2" | sha256sum -c -
tar -xjf "$work/libusb.tar.bz2" -C "$work"
cd "$work/libusb-$version"
./configure --prefix="$prefix" --libdir="$prefix/lib" --disable-static --enable-udev
make -j"$(n=$(nproc); [ "$n" -gt 8 ] && n=8; echo "$n")"
make install
mkdir -p "$prefix/share/doc/libusb"
cp COPYING "$prefix/share/doc/libusb/COPYING"
