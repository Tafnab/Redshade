# One source tree and one install, with separate processes for GTK and XRandR.
CXX ?= g++
CXXFLAGS ?= -O2 -g
override CXXFLAGS += -std=c++17 -Wall -Wextra -Wpedantic -D_GLIBCXX_ASSERTIONS -fstack-protector-strong -fPIE
DIST_CPPFLAGS := $(CPPFLAGS)
override CPPFLAGS += -Isrc -Icommon -Idaemon $(if $(findstring _FORTIFY_SOURCE,$(CXXFLAGS) $(DIST_CPPFLAGS)),,-D_FORTIFY_SOURCE=2)
override LDFLAGS += -pie -Wl,-z,relro,-z,now,-z,noexecstack
PREFIX ?= /usr/local
BINDIR = $(DESTDIR)$(PREFIX)/bin
SHARE = $(DESTDIR)$(PREFIX)/share
PKG_CONFIG ?= pkg-config
GLIB = glib-2.0
GTK = gtk+-3.0 gdk-x11-3.0 x11
GUI = gtkmm-3.0 gdk-x11-3.0 cairo xrandr x11
COMMON = build/common/core.o build/common/ipc.o
MODEL = build/src/model.o build/src/atlas.o
BINS = redshade redshaded redshade-gtk
TESTS = editor-tests core-tests preview-tests
APPS = redshade.desktop redshade-gtk.desktop
.PHONY: all clean install uninstall test integration-test tray-smoke-test deb
all: $(BINS)

build/src/%.o: PKGS = $(GUI)
build/daemon/%.o: PKGS = $(GLIB) xrandr x11
build/common/%.o: PKGS = $(GLIB)
build/tests/%.o: PKGS = $(GLIB) cairo xrandr x11
build/tray/%.o: PKGS = $(GTK)
build/tray/%.o: override CXXFLAGS += -Wno-deprecated-declarations
build/tests/%.o: override CXXFLAGS += -UNDEBUG
build/%.o: %.cpp | check-deps
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $$($(PKG_CONFIG) --cflags $(PKGS)) -MMD -MP -c $< -o $@

redshade: $(COMMON) $(MODEL) build/src/ui.o build/src/locations.o build/src/widgets.o build/src/outputs.o
	$(CXX) $^ $(LDFLAGS) $$($(PKG_CONFIG) --libs $(GUI)) -o $@
redshaded: $(COMMON) build/daemon/main.o build/daemon/randr.o
	$(CXX) $^ $(LDFLAGS) $$($(PKG_CONFIG) --libs $(GLIB) xrandr x11) -o $@
redshade-gtk: $(COMMON) build/tray/tray.o
	$(CXX) $^ $(LDFLAGS) $$($(PKG_CONFIG) --libs $(GTK)) -o $@
editor-tests: $(COMMON) $(MODEL) build/tests/editor-tests.o
	$(CXX) $^ $(LDFLAGS) $$($(PKG_CONFIG) --libs $(GLIB) cairo) -o $@
core-tests: $(COMMON) build/tests/core-tests.o
	$(CXX) $^ $(LDFLAGS) $$($(PKG_CONFIG) --libs $(GLIB)) -o $@
preview-tests: $(COMMON) $(MODEL) build/tests/preview-tests.o
	$(CXX) $^ $(LDFLAGS) $$($(PKG_CONFIG) --libs $(GLIB) cairo) -o $@
read-gamma: build/tests/read-gamma.o
	$(CXX) $^ $(LDFLAGS) -lXrandr -lX11 -o $@
test: all $(TESTS)
	./core-tests
	./editor-tests
	./preview-tests
integration-test: all read-gamma
	./tests/integration.sh
tray-smoke-test: all
	./tests/tray-smoke.sh

install: all
	install -d "$(BINDIR)" "$(SHARE)/applications" "$(SHARE)/doc/redshade"
	install -m755 $(BINS) "$(BINDIR)"
	install -m644 $(APPS) "$(SHARE)/applications"
	install -Dm644 packaging/kde/redshade.desktop \
		"$(SHARE)/plasma/systemsettings/externalmodules/redshade.desktop"
	install -m644 LICENSE README.md PACKAGING.md common/NOTICE "$(SHARE)/doc/redshade"
	install -m644 data/README.md "$(SHARE)/doc/redshade/map-data.md"
	@set -e; for icon in icons/*/apps/*; do install -Dm644 "$$icon" "$(SHARE)/icons/hicolor/$${icon#icons/}"; done
	@if test -z "$(DESTDIR)" && command -v gtk-update-icon-cache >/dev/null; then gtk-update-icon-cache -q -t -f "$(SHARE)/icons/hicolor" || :; fi
uninstall:
	@set -e; for bin in $(BINS); do rm -f "$(BINDIR)/$$bin"; done
	@for app in $(APPS); do rm -f "$(SHARE)/applications/$$app"; done
	rm -f "$(SHARE)/plasma/systemsettings/externalmodules/redshade.desktop"
	@for icon in icons/*/apps/*; do rm -f "$(SHARE)/icons/hicolor/$${icon#icons/}"; done
	@for doc in LICENSE NOTICE README.md PACKAGING.md map-data.md; do rm -f "$(SHARE)/doc/redshade/$$doc"; done
	@if test -z "$(DESTDIR)" && command -v gtk-update-icon-cache >/dev/null; then gtk-update-icon-cache -q -t -f "$(SHARE)/icons/hicolor" || :; fi

include packaging/targets.mk

deb: all
	rm -rf build/pkg
	$(MAKE) install PREFIX=/usr DESTDIR="$(CURDIR)/build/pkg"
	./packaging/build-deb.sh

clean:
	rm -rf build
	rm -f $(BINS) $(TESTS) read-gamma
-include $(wildcard build/*/*.d)
