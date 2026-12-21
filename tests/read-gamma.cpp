// Diagnostic helper for the Xvfb integration test; does not modify the display.
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <iostream>

int main() {
    Display* d = XOpenDisplay(nullptr);
    if (!d) {
        return 1;
    }
    auto* r = XRRGetScreenResources(d, DefaultRootWindow(d));
    if (!r || r->ncrtc < 1) {
        return 2;
    }
    auto* g = XRRGetCrtcGamma(d, r->crtcs[0]);
    if (!g || g->size < 2) {
        return 3;
    }
    for (int i = 0; i < g->size; ++i) {
        std::cout << g->red[i] << ',' << g->green[i] << ',' << g->blue[i] << '\n';
    }
    XRRFreeGamma(g);
    XRRFreeScreenResources(r);
    XCloseDisplay(d);
}
