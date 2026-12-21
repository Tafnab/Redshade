// SPDX-License-Identifier: MIT
#pragma once
#include <gdk/gdkx.h>
#include <gtk/gtk.h>

// The X selection identifies the tray on this display. The property carries
// no commands or settings. Its only purpose is to invalidate a snapshot.
namespace rs {
inline constexpr auto tray_name = "_REDSHADE_TRAY";
inline constexpr auto changed_name = "_REDSHADE_UPDATED";

inline bool notify_tray() {
    auto* display = gdk_display_get_default();
    if (!GDK_IS_X11_DISPLAY(display)) {
        return false;
    }
    auto* x = gdk_x11_display_get_xdisplay(display);
    auto owner = XGetSelectionOwner(x, XInternAtom(x, tray_name, False));
    if (!owner) {
        return false;
    }
    // The tray may quit between XGetSelectionOwner and XChangeProperty.
    gdk_x11_display_error_trap_push(display);
    auto property = XInternAtom(x, changed_name, False);
    unsigned char pulse = 1;
    XChangeProperty(x, owner, property, property, 8, PropModeReplace, &pulse, 1);
    XFlush(x);
    gdk_x11_display_error_trap_pop_ignored(display);
    return true;
}
} // namespace rs
