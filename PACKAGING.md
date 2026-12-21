# Redshade 1.0 native packages

Run commands from the Redshade 1.0 source root after extracting the packaging overlay there. All formats install the same editor, controller, tray, icons, launchers and offline map. The desktop is selected by the user. Installing a package never starts a controller or edits a home directory.

## Build on the target distribution

Use a clean system or build container for the distribution, release and CPU you intend to support. Building an RPM or Arch archive against Debian libraries can produce an unusable package even when the build succeeds. Run builds as a regular user. The native tools may ask to install missing build dependencies or require packaging privileges.

| Target | Command | Requirements and results |
| --- | --- | --- |
| Debian, Devuan and derivatives | `make deb` | Native dpkg-dev, binutils and development packages below. Creates redshade_1.0-2_ARCH.deb in this directory. |
| Debian source | `make deb-source` | dpkg-source writes the upstream archive, packaging archive and .dsc under dist/debian. |
| Debian source and binary | `make deb-full` | dpkg-buildpackage and debhelper 13+. Creates unsigned packages under dist/debian. |
| Fedora, compatible RPM systems, openSUSE | `make rpm` | Install rpm-build, the distro's standard build macros and the spec's BuildRequires. On Fedora use `sudo dnf builddep packaging/rpm/redshade.spec` with the builddep plugin. Outputs under dist/rpm/RPMS and SRPMS. openSUSE uses timezone and linux-glibc-devel. |
| Arch Linux x86_64 | `make arch` | Install base-devel. makepkg -sf installs missing dependencies via pacman and rebuilds in dist/arch. |
| Alpine Linux | `make alpine` | Enable community, install alpine-sdk, join the abuild group and configure an abuild signing key. abuild -r uses dist/alpine and writes to the configured local repository. |
| Void Linux | `make void VOID_PACKAGES=/absolute/path/to/void-packages` | Use a dedicated checkout initialized with ./xbps-src binary-bootstrap. The target puts the local template and tarball in srcpkgs/redshade and runs xbps-src. Look under hostdir/binpkgs. |
| Gentoo | `make gentoo` | Requires Portage, the Gentoo repository and installed build dependencies. Creates a local overlay in dist/gentoo, stages the source in its distfiles directory and invokes ebuild manifest clean package. Binary packages follow PKGDIR. |
| Nix on Linux | `make nix` | Requires nix-build and a recent nixpkgs on NIX_PATH with gtkmm3, libx11 and libxrandr. Builds a store path and a dist/result symlink. The recipe uses the Nix tzdata path and GTK wrappers. |

`make dist` needs GNU tar, gzip, GNU coreutils, make and a POSIX shell. It creates dist/redshade-1.0.tar.gz with a versioned source directory, a SHA256SUMS file and ready-to-build recipes in dist/arch, dist/alpine and dist/void. The .in files are templates. Checksums are generated from the exact local archive. Verify the source before building. No public source URL or repository signing key is assumed. The recipes are intended for local builds. Supply a real upstream URL and distribution maintainer information before public submission.

## Build and runtime requirements

On Debian or Devuan install the tools and headers with

```sh
sudo apt install build-essential pkg-config linux-libc-dev libgtkmm-3.0-dev libgtk-3-dev \
  libglib2.0-dev libcairo2-dev libx11-dev libxrandr-dev tzdata hicolor-icon-theme \
  dpkg-dev debhelper
make check-deps
make -j2 test
make deb
dpkg-deb -f ./redshade_1.0-2_*.deb Depends
```

All builds require a C++17 compiler with std::filesystem support, GNU make, Linux userspace headers, pkg-config or pkgconf, and development files for GTK 3.24+, GTKmm 3.24+, GDK X11, GLib 2.68+, Cairo, Xlib and XRandR. GTKmm pulls in its matching C++ binding headers. The toolchain supplies libc and C++ development files. The tests also use time zone data. The optional integration and tray smoke tests need Xvfb, xvfb-run, xauth and xwininfo. Ordinary unit tests need no desktop or X server.

The installed application uses these direct dependencies. Names in parentheses are Debian 12 examples. Native tools select the distribution's actual library packages and install their transitive requirements.

* C runtime and math library (libc6), compiler runtime (libgcc-s1) and C++ runtime (libstdc++6).
* GTK and GDK (libgtk-3-0), GTKmm and GDKmm (libgtkmm-3.0-1v5).
* GLib and GObject (libglib2.0-0), GLibmm (libglibmm-2.4-1v5), ATKmm (libatkmm-1.6-1v5), Pangomm (libpangomm-1.4-1v5) and libsigc++ (libsigc++-2.0-0v5).
* Cairo (libcairo2), Xlib (libx11-6) and XRandR (libxrandr2).
* IANA zone data including zone.tab (tzdata) and the fallback icon theme (hicolor-icon-theme). The Redshade artwork is bundled in PNG and SVG. The optional GeoNames city list from libtimezonemap-data improves map suggestions.

Debian uses dpkg-shlibdeps. RPM uses ELF dependency generation. Alpine and Void also inspect shared objects. Arch declares dependencies in PKGBUILD. Gentoo uses Portage atoms and the system toolchain. Nix records the referenced store paths. Each recipe includes the data dependencies. A plain make install does not resolve packages.

## Desktop requirements

Run the application in a Linux X11 session with RandR 1.2 or newer, writable gamma tables and a normal /proc mount. The tray needs an X11 status icon host or bridge. Login startup needs a session that honors XDG autostart. These are session capabilities. No desktop environment, display manager, init system, separate Natural Earth package, Python application runtime or Qt installation is required.

## Verification scope

The editor, controller and preview unit tests passed on a Debian build host. Debian source and binary generation were exercised using local Debian tools and library metadata. The RPM and Arch tools built test archives with native dependency checks disabled on that host. The Nix expression was parsed. Alpine, Void, Gentoo and Nix still require native builds. Test installation, upgrades, dependency resolution and desktop behavior on each target before publishing.
