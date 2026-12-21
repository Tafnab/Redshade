%global debug_package %{nil}
Name:           redshade
Version:        1.0
Release:        2%{?dist}
Summary:        GTK display color controls for X11
License:        MIT
Source0:        %{name}-%{version}.tar.gz
BuildRequires:  gcc-c++
BuildRequires:  make
BuildRequires:  pkgconfig(gtkmm-3.0) >= 3.24
BuildRequires:  pkgconfig(gtk+-3.0) >= 3.24
BuildRequires:  pkgconfig(gdk-x11-3.0)
BuildRequires:  pkgconfig(glib-2.0) >= 2.68
BuildRequires:  pkgconfig(cairo)
BuildRequires:  pkgconfig(x11)
BuildRequires:  pkgconfig(xrandr)
Requires:       hicolor-icon-theme
%if 0%{?suse_version}
BuildRequires:  linux-glibc-devel
BuildRequires:  timezone
Requires:       timezone
%else
BuildRequires:  kernel-headers
BuildRequires:  tzdata
Requires:       tzdata
%endif
# RPM adds the versioned shared library requirements from all three ELF files.

%description
A GTK settings editor, XRandR gamma controller and tray application
with per-output settings, offline maps and time-based schedules.

%prep
%setup -q

%build
make %{?_smp_mflags} CXXFLAGS="%{optflags}"

%check
make %{?_smp_mflags} test CXXFLAGS="%{optflags}"

%install
make install PREFIX=%{_prefix} DESTDIR="%{buildroot}"
rm -f "%{buildroot}%{_datadir}/doc/redshade/LICENSE"

%files
%license LICENSE
%{_bindir}/redshade
%{_bindir}/redshaded
%{_bindir}/redshade-gtk
%{_datadir}/applications/redshade*.desktop
%{_datadir}/icons/hicolor/*/apps/redshade*.png
%{_datadir}/icons/hicolor/*/apps/redshade*.svg
%{_datadir}/doc/redshade/
