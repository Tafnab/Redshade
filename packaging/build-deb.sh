#!/bin/sh
set -eu
dir=build/pkg
arch=$(dpkg --print-architecture)
mkdir -p "$dir/DEBIAN"
strip --strip-unneeded "$dir"/usr/bin/*
cp debian/copyright "$dir/usr/share/doc/redshade/copyright"
# Native builds resolve the actual ABI on the local distribution.
# A cross-build can supply the target sysroot's dependency list.
if [ -n "${REDSHADE_DEB_DEPENDS:-}" ]; then
    deps=$REDSHADE_DEB_DEPENDS
else
    result=$(dpkg-shlibdeps -O "$dir"/usr/bin/*)
    deps=$(printf '%s\n' "$result" | sed -n 's/^shlibs:Depends=//p')
    test -n "$deps" || exit 1
fi
cat > "$dir/DEBIAN/control" <<CONTROL
Package: redshade
Version: 1.0-2
Architecture: $arch
Section: x11
Priority: optional
Maintainer: Redshade local build <root@localhost>
Depends: $deps, tzdata, hicolor-icon-theme
Description: GTK display color adjustment for X11
 Redshade settings editor, redshaded gamma controller and Redshade tray.
 Includes offline geographic data and XDG desktop integration.
CONTROL
dpkg-deb --root-owner-group --build "$dir" "redshade_1.0-2_${arch}.deb"
