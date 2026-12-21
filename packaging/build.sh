#!/bin/sh
set -eu
base=$PWD
out=$base/dist
name=redshade-1.0
src=$name.tar.gz
case "$1" in
    deb-full|deb-source)
        # Keep debhelper output, the source tree and build products separate.
        mkdir -p "$out/debian"
        dir=$(mktemp -d "$out/debian/build.XXXXXXXX")
        trap 'rm -rf "$dir"' EXIT
        tar -xzf "$out/$src" -C "$dir" --strip-components=1
        cd "$dir"
        if [ "$1" = deb-source ]; then
            cd ..
            dpkg-source -b "$dir"
            exit 0
        fi
        dpkg-buildpackage -F -us -uc -sa
        ;;
    rpm)
        mkdir -p "$out/rpm"
        rpmbuild -ba --define "_topdir $out/rpm" --define "_sourcedir $out" \
            "$base/packaging/rpm/redshade.spec"
        ;;
    arch)
        cd "$out/arch"
        makepkg -sf
        ;;
    alpine)
        cd "$out/alpine"
        abuild -r
        ;;
    void)
        : "${VOID_PACKAGES:?Set VOID_PACKAGES to an initialized void-packages checkout}"
        cd "$VOID_PACKAGES"
        test -x ./xbps-src
        mkdir -p srcpkgs/redshade
        if [ -e srcpkgs/redshade/template ] &&
           ! grep -qx '# Redshade local recipe' srcpkgs/redshade/template; then
            echo "An unrelated redshade template already exists." >&2
            exit 1
        fi
        cp "$out/void/template" srcpkgs/redshade/
        mkdir -p srcpkgs/redshade/files
        cp "$out/$src" srcpkgs/redshade/files/
        ./xbps-src -f pkg redshade
        ;;
    gentoo)
        repo=$out/gentoo
        pkg=$repo/x11-misc/redshade
        mkdir -p "$repo/profiles" "$repo/metadata" "$pkg" "$repo/distfiles"
        echo redshade-local > "$repo/profiles/repo_name"
        echo 'masters = gentoo' > "$repo/metadata/layout.conf"
        cp "$out/$src" "$repo/distfiles/"
        cp "packaging/gentoo/$name.ebuild" "$pkg/"
        export DISTDIR="$repo/distfiles"
        ebuild "$pkg/$name.ebuild" manifest clean package
        ;;
    nix)
        nix-build packaging/nix/default.nix --out-link "$out/result"
        ;;
    *) exit 2 ;;
esac
