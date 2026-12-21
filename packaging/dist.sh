#!/bin/sh
# Include only project sources. Hash the finished archive outside the archive
# itself so local builds never need a download URL or an unchecked checksum.
set -eu
name=redshade-1.0
mkdir -p dist
tmp=$(mktemp -d dist/.stage.XXXXXXXX)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/$name"
cp -R Makefile LICENSE README.md PACKAGING.md redshade.desktop redshade-gtk.desktop common daemon data icons \
    packaging src tests tray "$tmp/$name/"
(
    cd "$tmp"
    tar --sort=name --owner=0 --group=0 --numeric-owner \
        --mtime="@${SOURCE_DATE_EPOCH:-1797724800}" -cf source.tar "$name"
    # Keep a pristine upstream archive for dpkg-source. The general
    # distribution also carries the maintained Debian packaging files.
    gzip -n -9 -c source.tar > upstream.tar.gz
    mkdir -p "$name/debian/source"
    for file in control rules copyright changelog source/format; do
        cp -p "../../debian/$file" "$name/debian/$file"
    done
    tar --sort=name --owner=0 --group=0 --numeric-owner \
        --mtime="@${SOURCE_DATE_EPOCH:-1797724800}" -rf source.tar "$name/debian"
    gzip -n -9 source.tar
)
mkdir -p dist/debian
mv "$tmp/upstream.tar.gz" dist/debian/redshade_1.0.orig.tar.gz
src="$name.tar.gz"
mv "$tmp/source.tar.gz" "dist/$src"
sha=$(sha256sum "dist/$src" | cut -d' ' -f1)
long=$(sha512sum "dist/$src" | cut -d' ' -f1)
for item in arch/PKGBUILD alpine/APKBUILD void/template; do
    folder=dist/${item%/*}
    mkdir -p "$folder"
    sed -e "s/@SHA256@/$sha/g" -e "s/@SHA512@/$long/g" \
        "packaging/$item.in" > "dist/$item"
    cp "dist/$src" "$folder/$src"
done
printf '%s  %s\n' "$sha" "$src" > dist/SHA256SUMS
echo "Created dist/$src and local recipes in dist/"
