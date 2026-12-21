#include "randr.hpp"
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <set>
#include <stdexcept>

namespace rs {
namespace {
int xerror = 0;

int handle_error(Display*, XErrorEvent* e) {
    xerror = e->error_code;
    return 0;
}

using Clock = std::chrono::steady_clock;
using Names = std::vector<std::string>;
using Topology = std::map<RRCrtc, Names>;

struct DisplayDeleter {
    void operator()(Display* d) const {
        if (d) {
            XCloseDisplay(d);
        }
    }
};

using Dpy = std::unique_ptr<Display, DisplayDeleter>;
using Resources = std::unique_ptr<XRRScreenResources, decltype(&XRRFreeScreenResources)>;
using Output = std::unique_ptr<XRROutputInfo, decltype(&XRRFreeOutputInfo)>;
using Gamma = std::unique_ptr<XRRCrtcGamma, decltype(&XRRFreeGamma)>;

// X errors are asynchronous. Flush each request before trusting its return data.
void check(Display* d) {
    XSync(d, False);
    if (xerror) {
        int e = xerror;
        xerror = 0;
        throw std::runtime_error("X11 request failed, error " + std::to_string(e));
    }
}

const Settings& select(const Config& cfg, const Names& ns) {
    if (ns.empty()) {
        throw std::runtime_error("empty controller output list");
    }
    const auto& p = cfg.for_output(ns.at(0));
    for (const auto& n : ns) {
        if (!same(p, cfg.for_output(n))) {
            throw std::runtime_error("conflicting settings for cloned outputs sharing one CRTC: " +
                                     safe_label(ns.at(0)) + " and " + safe_label(n));
        }
    }
    return p;
}
} // namespace

struct Randr::Impl {
    Dpy d;
    bool cached_resources = false;

    struct State {
        Names names;
        Ramp original, last, start;
        Clock::time_point began;
        bool fading = false;
    };

    std::map<RRCrtc, State> states;

    Impl() {
        XSetErrorHandler(handle_error);
        d.reset(XOpenDisplay(nullptr));
        if (!d) {
            throw std::runtime_error("cannot connect to X11 DISPLAY");
        }
        int event = 0, error = 0, major = 1, minor = 2;
        if (!XRRQueryExtension(d.get(), &event, &error) ||
            !XRRQueryVersion(d.get(), &major, &minor) || major < 1 || (major == 1 && minor < 2)) {
            throw std::runtime_error("RandR 1.2 or newer required");
        }
        cached_resources = major > 1 || minor >= 3;
        check(d.get());
    }

    // A CRTC owns the gamma table. Multiple output names can refer to that one table.
    Topology topology() {
        Topology t;
        std::size_t total = 0;
        std::set<std::string> seen;
        int screens = ScreenCount(d.get());
        if (screens < 1 || screens > 255) {
            throw std::runtime_error("invalid X screen count");
        }
        for (int s = 0; s < screens; ++s) {
            // Prefer the server's current topology over a hardware rescan
            // on each gamma update (RandR 1.3 and newer).
            auto root = RootWindow(d.get(), s);
            Resources r(cached_resources ? XRRGetScreenResourcesCurrent(d.get(), root)
                                         : XRRGetScreenResources(d.get(), root),
                        XRRFreeScreenResources);
            check(d.get());
            if (!r || r->noutput < 0 || r->noutput > static_cast<int>(max_monitors) ||
                r->ncrtc < 0 || r->ncrtc > static_cast<int>(max_monitors) ||
                (r->noutput && !r->outputs)) {
                throw std::runtime_error("invalid RandR resources");
            }
            for (int i = 0; i < r->noutput; ++i) {
                if (++total > max_monitors) {
                    throw std::runtime_error("too many RandR outputs");
                }
                Output o(XRRGetOutputInfo(d.get(), r.get(), r->outputs[i]), XRRFreeOutputInfo);
                check(d.get());
                if (!o) {
                    throw std::runtime_error("output query failed");
                }
                if (o->connection != RR_Connected || o->crtc == None) {
                    continue;
                }
                if (o->nameLen < 1 || o->nameLen > 128 || !o->name) {
                    throw std::runtime_error("invalid output name length");
                }
                std::string n(o->name, static_cast<std::size_t>(o->nameLen));
                if (!seen.insert(n).second) {
                    throw std::runtime_error("ambiguous duplicate output name across X screens");
                }
                t[o->crtc].push_back(n);
            }
        }
        for (auto& [id, ns] : t) {
            std::sort(ns.begin(), ns.end());
        }
        return t;
    }

    int size(RRCrtc id) {
        int n = XRRGetCrtcGammaSize(d.get(), id);
        check(d.get());
        if (n < 2 || n > static_cast<int>(max_ramp)) {
            throw std::runtime_error("unsupported gamma ramp size");
        }
        return n;
    }

    // Capture the baseline before the first write. Never use an already adjusted ramp as a new
    // baseline.
    Ramp read(RRCrtc id) {
        int n = size(id);
        Gamma g(XRRGetCrtcGamma(d.get(), id), XRRFreeGamma);
        check(d.get());
        if (!g || g->size != n || !g->red || !g->green || !g->blue) {
            throw std::runtime_error("invalid gamma reply");
        }
        Ramp r;
        std::array<unsigned short*, 3> src { g->red, g->green, g->blue };
        for (std::size_t c = 0; c < 3; ++c) {
            auto* a = src.at(c);
            r.at(c).assign(a, a + n);
        }
        return r;
    }

    // Monitor modes may have changed since the previous pass. Recheck all channel lengths before
    // copying.
    void write(RRCrtc id, const Ramp& r) {
        int n = size(id);
        for (const auto& c : r) {
            if (c.size() != static_cast<std::size_t>(n)) {
                throw std::runtime_error("gamma ramp size changed");
            }
        }
        Gamma g(XRRAllocGamma(n), XRRFreeGamma);
        if (!g || g->size != n || !g->red || !g->green || !g->blue) {
            throw std::runtime_error("gamma allocation failed");
        }
        std::array<unsigned short*, 3> dest { g->red, g->green, g->blue };
        for (std::size_t c = 0; c < 3; ++c) {
            std::copy(r.at(c).begin(), r.at(c).end(), dest.at(c));
        }
        XRRSetCrtcGamma(d.get(), id, g.get());
        check(d.get());
    }
};

Randr::Randr() : p(std::make_unique<Impl>()) {
}

Randr::~Randr() {
    restore();
}

void Randr::list() {
    for (auto& [id, ns] : p->topology()) {
        for (auto& n : ns) {
            std::cout << safe_label(n) << "\tCRTC=" << id << "\n";
        }
    }
}

std::vector<OutputStatus> Randr::outputs() {
    std::vector<OutputStatus> result;
    for (const auto& [id, ns] : p->topology()) {
        auto it = p->states.find(id);
        std::string state = it == p->states.end() ? "restored / unmanaged"
                            : it->second.fading   ? "transitioning"
                                                  : "managed";
        for (const auto& n : ns) {
            result.push_back({ n, id, state });
        }
    }
    return result;
}

void Randr::validate(const Config& c) {
    for (const auto& [id, ns] : p->topology()) {
        const auto& s = select(c, ns);
        if (s.enabled) {
            p->size(id);
        }
    }
}

void Randr::update(const Config& config, bool enabled, bool transition) {
    auto topology = p->topology();
    auto now = Clock::now();
    auto wall = std::time(nullptr);
    // Check every group before changing any output; clone conflicts reject a reload.
    for (const auto& [id, outputs] : topology) {
        const auto& settings = select(config, outputs);
        if (enabled && settings.enabled) {
            p->size(id);
        }
    }

    // Retire disappeared or reassigned controllers before capturing new baselines.
    for (auto it = p->states.begin(); it != p->states.end();) {
        auto found = topology.find(it->first);
        if (found ==
            topology.end()) { // Restore an inactive CRTC where the driver still permits it.
            try {
                p->write(it->first, it->second.original);
            } catch (const std::exception& e) {
                std::cerr << "Disconnected CRTC restore: " << e.what() << '\n';
            }
            it = p->states.erase(it);
            continue;
        }
        if (found->second != it->second.names ||
            p->size(it->first) != static_cast<int>(it->second.original.at(0).size())) {
            if (p->size(it->first) == static_cast<int>(it->second.original.at(0).size())) {
                p->write(it->first, it->second.original);
            } else {
                std::cerr << "Gamma dimensions changed; old ramp cannot be restored\n";
            }
            it = p->states.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto& [id, outputs] : topology) {
        const auto& settings = select(config, outputs);
        bool active = enabled && settings.enabled;
        auto it = p->states.find(id);
        bool fresh = false;
        if (it == p->states.end()) {
            if (!active) {
                continue;
            }
            auto original = p->read(id);
            it = p->states
                     .emplace(id, Impl::State { outputs, original, original, original, now, false })
                     .first;
            fresh = true;
        }
        auto& state = it->second;
        Ramp desired =
            active ? transform(state.original, target(settings, config, wall), settings.preserve)
                   : state.original;

        // A new transition starts at the last ramp sent, including mid-fade.
        if (transition || fresh) {
            state.fading = settings.fade;
            if (state.fading) {
                state.start = state.last;
                state.began = now;
            }
        }
        double fraction =
            state.fading ? std::chrono::duration<double>(now - state.began).count() / 2. : 1.;
        if (fraction >= 1.) {
            state.fading = false;
        }
        auto next = state.fading ? blend(state.start, desired, fraction) : desired;
        if (next != state.last) {
            p->write(id, next);
            state.last = std::move(next);
        }
        if (!active && !state.fading) {
            p->states.erase(it);
        }
    }
}

// Restoration is best effort. A driver error on one output must not skip the others.
void Randr::restore() noexcept {
    if (!p) {
        return;
    }
    for (auto& [id, s] : p->states) {
        try {
            p->write(id, s.original);
        } catch (const std::exception& e) {
            std::cerr << "Restore failed for CRTC " << id << ": " << e.what() << '\n';
        }
    }
    p->states.clear();
}
} // namespace rs
