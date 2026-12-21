// SPDX-License-Identifier: MIT
#include "outputs.hpp"
#include <X11/extensions/Xrandr.h>
#include <gdk/gdkx.h>
#include <map>
#include <set>
#include <stdexcept>

namespace editor {
namespace {
struct Screen {
    Output output;
    GdkRectangle bounds;
};

// Capture an XRandR snapshot only when opening, identifying or applying. Use
// the X connection GTK already authenticated. Read no gamma data here.
std::vector<Screen> discover() {
    GdkDisplay* display = gdk_display_get_default();
    if (!display || !GDK_IS_X11_DISPLAY(display)) {
        return {};
    }
    auto* xdisplay = gdk_x11_display_get_xdisplay(display);
    using Resources = std::unique_ptr<XRRScreenResources, decltype(&XRRFreeScreenResources)>;
    using Info = std::unique_ptr<XRROutputInfo, decltype(&XRRFreeOutputInfo)>;
    using Crtc = std::unique_ptr<XRRCrtcInfo, decltype(&XRRFreeCrtcInfo)>;
    const int scale = std::max(1, gdk_window_get_scale_factor(gdk_get_default_root_window()));
    std::vector<Screen> found;
    std::set<string> names;

    int major = 1, minor = 3;
    if (!XRRQueryVersion(xdisplay, &major, &minor) || major < 1 || (major == 1 && minor < 2)) {
        return {};
    }
    for (int i = 0; i < ScreenCount(xdisplay); ++i) {
        Window root = RootWindow(xdisplay, i);
        auto* raw = (major > 1 || minor >= 3) ? XRRGetScreenResourcesCurrent(xdisplay, root)
                                              : XRRGetScreenResources(xdisplay, root);
        Resources resources(raw, XRRFreeScreenResources);
        if (!resources || resources->noutput < 0 ||
            resources->noutput > static_cast<int>(rs::max_monitors) ||
            (resources->noutput > 0 && !resources->outputs)) {
            continue;
        }
        for (int j = 0; j < resources->noutput; ++j) {
            Info info(XRRGetOutputInfo(xdisplay, raw, resources->outputs[j]), XRRFreeOutputInfo);
            if (!info || !info->crtc || info->connection != RR_Connected || !info->name ||
                info->nameLen < 1 || info->nameLen > 128) {
                continue;
            }
            string name(info->name, static_cast<std::size_t>(info->nameLen));
            if (!rs::valid_output_name(name)) {
                throw std::runtime_error("Invalid XRandR connector name.");
            }
            if (!names.insert(name).second || names.size() > rs::max_monitors) {
                throw std::runtime_error("Duplicate or excessive XRandR connector names.");
            }
            Crtc crtc(XRRGetCrtcInfo(xdisplay, raw, info->crtc), XRRFreeCrtcInfo);
            if (!crtc || !crtc->mode) {
                continue;
            }
            found.push_back(
                { { name, info->crtc },
                  { crtc->x / scale, crtc->y / scale, static_cast<int>(crtc->width) / scale,
                    static_cast<int>(crtc->height) / scale } });
        }
    }
    return found;
}
} // namespace

std::vector<Output> monitors() {
    std::vector<Output> result;
    for (const auto& screen : discover()) {
        result.push_back(screen.output);
    }
    return result;
}

Identifiers::~Identifiers() {
    timeout.disconnect();
}

void Identifiers::show() {
    timeout.disconnect();
    labels.clear();
    auto screens = discover();
    if (screens.empty()) {
        throw std::runtime_error("No active XRandR monitors found.");
    }
    // Clones share screen coordinates, so put both names on one label.
    std::map<unsigned long, string> names;
    for (const auto& screen : screens) {
        auto& caption = names[screen.output.crtc];
        if (!caption.empty()) {
            caption += " / ";
        }
        caption += screen.output.name;
    }
    for (const auto& screen : screens) {
        auto& caption = names.at(screen.output.crtc);
        if (caption.empty()) {
            continue;
        }
        auto window = std::make_unique<Gtk::Window>(Gtk::WINDOW_POPUP);
        window->set_accept_focus(false);
        window->set_keep_above(true);
        window->set_border_width(20);
        auto* text = Gtk::manage(new Gtk::Label());
        text->set_markup("<span size='xx-large' weight='bold'>" +
                         Glib::Markup::escape_text(caption) + "</span>");
        window->add(*text);
        window->show_all();
        int width = 0, height = 0;
        window->get_size(width, height);
        const auto& bounds = screen.bounds;
        window->move(bounds.x + (bounds.width - width) / 2,
                     bounds.y + (bounds.height - height) / 2);
        labels.push_back(std::move(window));
        caption.clear();
    }
    timeout = Glib::signal_timeout().connect(
        [this] {
            labels.clear();
            return false;
        },
        3000);
}
} // namespace editor
