# Redshade local package
EAPI=8
inherit xdg

DESCRIPTION="GTK monitor color controls for X11"
SRC_URI="${P}.tar.gz"
RESTRICT="fetch mirror"
LICENSE="MIT"
SLOT="0"
KEYWORDS="~amd64 ~arm64"

RDEPEND="
    dev-cpp/gtkmm:3.0[X]
    x11-libs/gtk+:3[X]
    >=dev-libs/glib-2.68:2
    dev-cpp/glibmm:2
    dev-cpp/atkmm:0
    dev-cpp/pangomm:1.4
    dev-libs/libsigc++:2
    x11-libs/cairo
    x11-libs/libX11
    x11-libs/libXrandr
    sys-libs/timezone-data
    x11-themes/hicolor-icon-theme"
DEPEND="${RDEPEND} sys-kernel/linux-headers"
BDEPEND="virtual/pkgconfig sys-libs/timezone-data"

src_test() {
    emake test
}

src_install() {
    emake PREFIX=/usr DESTDIR="${D}" install
    dodoc README.md PACKAGING.md common/NOTICE
    newdoc data/README.md map-data.md
    rm -r "${ED}/usr/share/doc/redshade" || die
}
