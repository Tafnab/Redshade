# Redshade

<img src="icons/128x128/apps/redshade.png" align="right" width="88" alt="">

Redshade automatically adjusts monitor color temperature, brightness and gamma for day and night on Linux X11 desktops. It supports independent monitor profiles, solar and fixed schedules, an offline location map and live previews.

Originally, I was using Redshift for color changes. You had to be an expert on the configuration file format to get it to work. After several years of using a Yad configuration dialog which occasionally blew away my configuration, I switched to proper C++/C for the configuration editor, but also had to write a new daemon to deal with the new options.

Hopefully, this works out better for everyone.

![Redshade Settings with separate day and night controls and a dawn and dusk schedule](screenshots/settings.png)

## Features

- **Configuration dialog.** Configure all Redshade daemon settings in one dialog. It integrates with the Xfce Settings Manager.
- **Independent monitor profiles.** Use common settings for all monitors or configure each monitor separately.
- **Day and night controls.** Choose a color temperature from 1,000 to 25,000 K, adjust brightness, and link the RGB gamma controls or tune each channel separately.
- **Two ways to schedule changes.** Set the start and end of dawn and dusk yourself, or follow the sun as the seasons change. Solar mode lets you choose the elevations at which transitions begin and end.
- **Offline location map.** Drop a pin, enter coordinates or choose a saved location. Redshade makes no network requests. Fixed hours work without a location.
- **Saved locations.** Switch between saved locations using a drop-down menu.
- **Temporary suspension and live previews.** Pause adjustments or preview day and night settings before saving them.
- **Desktop tray icon.** Open the configuration dialog, suspend or resume adjustments, or inspect the active configuration.
- **Redshade Daemon.** Our fabulous redshade daemon knows all the tricks, especially for idependent monitors.  You can even HUP the daemon to reread the configuration.

## Screenshots

### Manage Locations

![Manage Locations with the ordered list of saved places](screenshots/locations.png)

### Edit Location

![Edit Location with an offline map, coordinates and time zone selector](screenshots/map.png)

### Tray menu

![Redshade tray menu with suspension intervals](screenshots/tray.png)

### Help

![Redshade help for all sections of the configuration dialog](screenshots/help.png)

## Desktop requirements

Redshade 1.0 runs in a Linux X11 session with XRandR 1.2 or later, writable gamma tables and a mounted `/proc`. It has no native Wayland backend. Xfce is optional.

The tray needs an X11 status icon host or bridge. **Start at login** requires a desktop that supports XDG autostart. Mirrored outputs that share a gamma table must use matching settings. Brightness adjustments use the display's gamma table and leave the hardware backlight unchanged.

## Installation

Choose one installation method. Installation leaves the controller stopped and your personal settings untouched.

### Install a Debian package

If you already have a Redshade `.deb` built for your distribution, release and CPU, open a terminal in its directory. For example, for the 1.0-1 amd64 build on Debian 12 or MX Linux 23, run

```sh
sudo apt install ./redshade_1.0-1_amd64.deb
```

Use the actual filename if the revision or architecture differs. Continue with [First run](#first-run).

### Build from source

Clone this repository or extract the source archive. Open a terminal in the directory containing `Makefile` and `PACKAGING.md`.

On Debian 12, Devuan 5, MX Linux 23 and compatible systems, install the build dependencies with

```sh
sudo apt update
sudo apt install build-essential pkg-config linux-libc-dev libgtkmm-3.0-dev \
  libgtk-3-dev libglib2.0-dev libcairo2-dev libx11-dev libxrandr-dev \
  tzdata hicolor-icon-theme
```

On other distributions, install a C++17 compiler with `std::filesystem`, GNU Make, Linux userspace headers, pkg-config, time zone data, the hicolor icon theme and development files for GTK 3.24+, gtkmm 3.24+, GDK X11, GLib 2.68+, Cairo, Xlib and XRandR.

Check the libraries, compile all three programs and run the unit tests as a regular user.

```sh
make check-deps
make -j2
make test
```

#### Option A — Install directly under `/usr/local`

```sh
sudo make install
```

#### Option B — Build and install a local Debian or Devuan package

This lets APT track the installed files.

```sh
sudo apt install dpkg-dev binutils
make deb
sudo apt install "./redshade_1.0-2_$(dpkg --print-architecture).deb"
```

For RPM, Arch, Alpine, Void, Gentoo and Nix builds, see [Native packages](PACKAGING.md). The guide lists build requirements and testing status for each recipe. Build on the target distribution.

## First run

1. Stop any other color adjustment program and disable its login entry. Two controllers can overwrite each other's settings.
2. Open **Redshade Settings** from the settings menu or run `redshade` as your desktop user.
3. Choose **Fixed times** for a clock schedule. For **Solar elevation**, add a location under **Manage**, check the suggested time zone and select the saved location.
4. Choose **Start at login** if desired, then click **Apply**. This saves the configuration and reloads a running controller.
5. Click **Start Controller** to begin adjusting the display now. Try **Preview Night** to see the evening colors during the day. Click again to end the preview early.

If the controller is stopped, **Apply** saves your settings without starting it. Previewing a draft leaves the saved settings unchanged. **Stop Controller** restores the original gamma tables. **Quit Tray** leaves the controller running.

## Using more than one monitor

Set up **Common** first. Turn on **Independent settings**, click **Identify**, then choose a connector such as `DP-1`. A new profile starts with a copy of the current Common settings. Change its day or night values, preview them on that screen and click **Apply**.

Redshade remembers profiles by connector name. Unplugging a monitor hides its profile and keeps the saved settings. Moving the same monitor to another connector can select a different profile.

## Configuration and command line

The package includes the settings editor (`redshade`), the background controller (`redshaded`) and the tray (`redshade-gtk`). One controller manages all active outputs on the X display.

| Command | Purpose |
| --- | --- |
| `redshade` | Open Settings |
| `redshade-gtk --start` | Launch the tray and start the controller |
| `redshaded --list-monitors` | List active connector names |
| `redshaded --status` | Show current controller and output settings |
| `redshaded --check-config` | Validate the saved configuration |
| `redshaded --reload` | Reload the configuration without restarting |
| `redshaded --stop` | Restore the original gamma tables and exit the controller |

Settings normally saves your configuration to `~/.config/redshade/redshade.conf`. See the [sample configuration](tests/sample.conf). **Apply** rewrites the file, including comments and formatting. After editing it by hand, click **Revert** in an open editor to load your changes. The controller also accepts `SIGHUP` and keeps the last working settings if a reload fails.

The managed login entry normally lives at `~/.config/autostart/redshade.desktop`. After moving an installation, click **Apply** again to update the executable path.

## Packages

I have configured make deb, rpm, arch, void, and alpine.  Only Debian package has been tested.  In fact, consider this package quality alpha.  If I were you, I would build from source and `make install'. 

## Uninstall

If you built and installed from source, first clear **Start at login**, click **Apply**, then stop the controller and quit the tray.

- For a Debian package, run `sudo apt remove redshade`.
- For a direct source installation, run `sudo make uninstall` from the source directory with the same `PREFIX` used to install.

## Tests

`make test` runs the controller, editor and preview tests without an X server. For additional checks on a virtual display, run the following on Debian or Devuan.

```sh
sudo apt install xvfb xauth x11-utils
make integration-test
make tray-smoke-test
```

## License and credits

Redshade's code and original icons use the [MIT License](LICENSE). See the [third-party notices](common/NOTICE) and [map data credits](data/README.md).
