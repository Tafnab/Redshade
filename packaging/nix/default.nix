{ pkgs ? import <nixpkgs> {} }:
let
  inherit (pkgs) lib stdenv;
  zones = "${pkgs.tzdata}/share/zoneinfo";
in stdenv.mkDerivation {
  pname = "redshade";
  version = "1.0";
  src = ../../dist/redshade-1.0.tar.gz;
  nativeBuildInputs = with pkgs; [ pkg-config wrapGAppsHook3 ];
  buildInputs = with pkgs; [
    gtk3 gtkmm3 glib glibmm_2_4 atkmm pangomm_1_4 cairo
    libx11 libxrandr hicolor-icon-theme
  ];
  # gtkmm3 propagates the C++ binding dependencies. The compiler supplies
  # libc, its C++ runtime and system headers through stdenv.
  postPatch = ''
    substituteInPlace common/core.cpp src/model.cpp src/atlas.cpp \
      --replace-fail /usr/share/zoneinfo "${zones}"
    export TZDIR="${zones}"
  '';
  makeFlags = [ "PREFIX=$(out)" ];
  doCheck = true;
  checkTarget = "test";
  preFixup = ''
    gappsWrapperArgs+=(
      --set TZDIR "${zones}"
      --prefix XDG_DATA_DIRS : "$out/share:${pkgs.hicolor-icon-theme}/share"
    )
  '';
  meta = {
    description = "GTK monitor color controls for X11";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
    mainProgram = "redshade";
  };
}
