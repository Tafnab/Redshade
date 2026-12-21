#include "core.hpp"
#include "suspension.hpp"
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <random>
#include <stdexcept>
using namespace rs;

void bad(const std::string& s) {
    bool rejected = false;
    try {
        parse(s);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    assert(rejected);
}

int main() {
    auto c = parse(
        "[monitor:DP-1]\ntemp-night=3500\n[redshade]\ntemp-day=6600\ngamma=1.2\ngamma-night=0.9\n");
    assert(c.for_output("DP-1").night.temp == 3500);
    assert(c.for_output("DP-1").day.temp == 6600);
    assert(c.for_output("DP-1").night.gamma.at(0) == .9);
    assert(c.for_output("HDMI-1").night.temp == 4500);
    assert(c.locations.empty());
	assert(parse("[redshade]\ntemp-day=6000\n").defaults.day.temp == 6000);
	bad("[redshade]\n[redshade]\n");
	bad("[unknown]\ntemp-day=6000\n");
    const std::string h = "[redshade]\n";
    for (auto x : { "temp-day=999",
                    "temp-day=25001",
                    "temp-day=2147483648",
                    "temp-day=6500;evil",
                    "gamma=NaN",
                    "gamma=inf",
                    "gamma=1:2",
                    "gamma=1:2:3:4",
                    "gamma=0",
                    "brightness=1.01",
                    "fade=2",
                    "schedule=solar",
                    "location-provider=geoclue2",
                    "adjustment-method=drm",
                    "hook=/bin/sh",
                    "gamma=$(id)",
                    "dawn-time=25:00",
                    "dawn-time=10:00-20:00\ndusk-time=18:00-19:00",
                    "elevation-low=95",
                    "temp-day=6500\ntemp-day=6500",
                    "[monitor:DP-1]\n[monitor:DP-1]",
                    "[monitor:../../;evil]",
                    "[manual]\nlat=91\nlon=0",
                    "[randr]\ncrtc=1" }) {
        bad(h + x + "\n");
    }
    bad(h + std::string(1, '\0'));
    bad(h + std::string(1, '\x1b'));
    bad(h + std::string(1025, 'a'));
    bad(std::string(max_file + 1, 'a'));
    std::string many = h;
    for (int i = 0; i < 256; ++i) {
        many += "[monitor:M" + std::to_string(i) + "]\n";
    }
    bad(many);
    // Time-based actions must survive a closed client and support early cancellation.
    using namespace std::chrono_literals;
    Adjustment state;
    const auto start = Adjustment::Time {};
    for (int duration : { 30, 60, 120 }) {
        state.suspend(duration, start);
        auto end = start + std::chrono::minutes(duration);
        assert(!state.enabled() && state.suspended());
        assert(!state.expire(end - 1ms));
        assert(state.expire(end) && state.enabled());
    }
    state.suspend(30, start);
    state.set_enabled(true);
    assert(!state.suspended() && state.enabled());
    state.suspend(60, start);
    state.set_enabled(false);
    assert(!state.expire(start + 3h) && !state.enabled());
    auto sol = parse(h + "schedule=solar\nlocation-provider=manual\n[manual]\nlat=0\nlon=0\n");
    assert(sol.locations.size() == 1);
    assert(target(sol.defaults, sol, 1710936000).temp > 6400);
    setenv("TZ", "UTC", 1);
    tzset();
    auto fixed = parse(h + "dawn-time=06:00-07:00\ndusk-time=18:00-19:00\n");
    assert(target(fixed.defaults, fixed, 0).temp == 4500);
    assert(target(fixed.defaults, fixed, 6 * 3600 + 1800).temp == 5500);
    assert(target(fixed.defaults, fixed, 12 * 3600).temp == 6500);
    assert(target(fixed.defaults, fixed, 18 * 3600 + 1800).temp == 5500);
    auto r = linear(256);
    assert(transform(r, Color {}, true) == r);
    auto warm = transform(r, Color { 3500, 1, { 1, 1, 1 } }, true);
    assert(warm.at(2).back() < warm.at(0).back());
    assert(blend(r, warm, 0) == r);
    assert(blend(r, warm, 1) == warm);
    assert(transform(r, Color { 25000, 1, { 1, 1, 1 } }, true).at(2).back() == 65535);
    bool thrown = false;
    try {
        linear(65537);
    } catch (...) {
        thrown = true;
    }
    assert(thrown);
    std::mt19937 rng(47);
    for (int i = 0; i < 10000; ++i) {
        std::string s = h;
        for (unsigned j = 0, n = rng() % 128; j < n; ++j) {
            s += static_cast<char>(rng() % 256);
        }
        try {
            (void)parse(s);
        } catch (const std::runtime_error&) {
        }
    }
    std::cout << "Core tests passed (including 10,000 malformed-input trials)\n";
}
