# These targets are optional. Plain make needs no distribution tooling.
.PHONY: check-deps dist recipes deb-full deb-source rpm arch alpine void gentoo nix
check-deps:
	@$(PKG_CONFIG) --print-errors --exists 'glib-2.0 >= 2.68' 'gtk+-3.0 >= 3.24' 'gtkmm-3.0 >= 3.24' gdk-x11-3.0 cairo x11 xrandr

dist recipes:
	./packaging/dist.sh

deb-full deb-source rpm arch alpine void gentoo nix: dist
	+./packaging/build.sh $@
