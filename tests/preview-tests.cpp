// SPDX-License-Identifier: MIT
#include "controller.hpp"
#include "model.hpp"
#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;
using rs::Preview;
using Outputs = std::vector<rs::OutputStatus>;
const Outputs active { { "DP-1", 10, "" }, { "HDMI-1", 11, "" } };
const std::string id = "a68105a1-1815-49e8-8a9b-7a0cf7944630";
const auto now = Preview::Clock::time_point {};

template <class Action> void reject(Action action) {
    bool failed = false;
    try {
        action();
    } catch (const std::exception&) {
        failed = true;
    }
    assert(failed);
}

void preview_tests() {
    const auto file = "[redshade]\nindependent=0\ntemp-day=6100\n[monitor:DP-1]\ntemp-day=5500\n";
    const auto config = rs::parse(file);
    assert(config.for_output("DP-1").day.temp == 6100);
    assert(config.monitors.at("DP-1").day.temp == 5500);
    auto draft = config.defaults;
    draft.night = { 3200, 0.68, { 0.8, 1, 1.45 } };
    auto message = editor::preview_command(draft, true, "DP-1", id);
    auto preview = Preview::parse_request(message, active, now);
    assert(preview.until == now + 20s);
    assert(preview.token == id && preview.period == "night");
    auto changed = preview.overlay(config, true);
    assert(changed.for_output("DP-1").night.temp == 3200);
    assert(changed.for_output("DP-1").day.gamma.at(2) == 1.45);
    assert(changed.for_output("HDMI-1").day.temp == 6100);
    assert(config.defaults.night.temp != 3200);
    auto otherwise_off = preview.overlay(config, false);
    assert(!otherwise_off.for_output("HDMI-1").enabled);
    assert(otherwise_off.for_output("DP-1").enabled);
    assert(preview.attached != Preview::topology({ active.back() }));
    assert(preview.attached != Preview::topology({ { "DP-1", 13, "" }, active.back() }));
    reject([&] {
        Preview::parse_request(message, { active.back() }, now);
    });
    reject([&] {
        Preview::parse_request(message, {}, now);
    });
    auto mirrors = active;
    mirrors.back().crtc = 10;
    reject([&] {
        Preview::parse_request(message, mirrors, now);
    });
    auto common =
        Preview::parse_request(editor::preview_command(draft, true, "", id), mirrors, now);
    assert(common.overlay(config, true).for_output("HDMI-1").day.temp == 3200);
    reject([&] {
        Preview::parse_request(message + " unexpected", active, now);
    });
    for (const auto& bad : { "day * 999 1 1 0", "night DP-1 5000 nan 1 1", "day * 5000 1 1:2:11 1",
                             "day * 5000 1 1:2 0", "day * 5000 1 1 2", "tomorrow * 5000 1 1 1" }) {
        reject([&] {
            Preview::parse_request("preview " + id + " " + bad, active, now);
        });
    }
    reject([] {
        rs::parse("[redshade]\nindependent=2\n");
    });
    reject([] {
        rs::parse("[redshade]\n[monitor:DP-1]\nindependent=1\n");
    });
}

// Test the production command handler with two independent gamma tables.
// No X server, physical gamma change, socket or test-only daemon mode.
struct SimulatedDisplay {
    Outputs connections = active;
    rs::Config last;
    bool enabled = false;

    Outputs outputs() {
        return connections;
    }

    void validate(const rs::Config&) {
    }

    void update(const rs::Config& settings, bool on, bool) {
        last = settings;
        enabled = on;
    }
};

void controller_tests() {
    SimulatedDisplay display;
    auto config =
        rs::parse("[redshade]\nindependent=0\ntemp-day=6200\n[monitor:DP-1]\ntemp-day=4800\n");
    Controller controller("", config, display);
    auto run = [&](const std::string& message) {
        auto reply = controller.handle_command(message);
        assert(reply.rfind("OK\t", 0) == 0);
        return reply;
    };
    auto tick = [&](int seconds) {
        controller.update_if_due(Clock::now() + std::chrono::seconds(seconds), true);
    };
    tick(0);
    assert(display.last.for_output("DP-1").day.temp == 6200);
    auto draft = config.defaults;
    draft.night.temp = 3000;
    draft.day.temp = 6900;
    auto first = editor::preview_command(draft, true, "DP-1", id);
    auto next = id;
    next.front() = 'b';
    auto second = editor::preview_command(draft, false, "HDMI-1", next);
    run(first);
    assert(display.last.for_output("DP-1").night.temp == 3000);
    assert(run("status").find("Preview\tnight / DP-1") != std::string::npos);
    run(second);
    run("end-preview " + id);
    tick(16);
    assert(display.last.for_output("HDMI-1").night.temp == 6900);
    assert(display.last.for_output("DP-1").day.temp == 6200);
    tick(21);
    assert(display.last.for_output("HDMI-1").day.temp == 6200);
    assert(run("status").find("Preview\tOff") != std::string::npos);
    run("suspend 30");
    run(first);
    assert(display.enabled && !display.last.for_output("HDMI-1").enabled);
    run("end-preview " + id);
    tick(0);
    assert(!display.enabled);
    run("enable");
    run(first);
    display.connections.erase(display.connections.begin());
    tick(0);
    assert(run("status").find("Preview\tOff") != std::string::npos);
    reject([&] {
        run(first);
    });
    assert(display.enabled && display.last.for_output("HDMI-1").day.temp == 6200);
    run(second);
    run("disable");
    tick(0);
    assert(!display.enabled);
}

void login_tests() {
    namespace fs = std::filesystem;
    char directory[] = "/tmp/redshade-login-XXXXXX";
    if (!mkdtemp(directory) || setenv("XDG_CONFIG_HOME", directory, 1)) {
        throw std::runtime_error("Could not isolate login entry");
    }
    auto entry = fs::path(directory) / "autostart/redshade.desktop";
    editor::set_autostart(true);
    const auto text = rs::read_config(entry);
    assert(text.find("/redshade-gtk\" --start") != std::string::npos);
    editor::set_autostart(true);
    assert(rs::read_config(entry) == text);
    editor::set_autostart(false);
    assert(!fs::exists(entry));
    std::ofstream(entry) << "Another entry\n";
    reject([] {
        editor::set_autostart(false);
    });
    reject([] {
        editor::set_autostart(true);
    });
    assert(rs::read_config(entry) == "Another entry\n");
    fs::remove(entry);
    fs::create_symlink("/dev/null", entry);
    reject([] {
        editor::set_autostart(true);
    });
    fs::remove_all(directory);
}
} // namespace

int main() {
    preview_tests();
    controller_tests();
    login_tests();
    std::cout << "Preview, mode and autostart tests passed.\n";
}
