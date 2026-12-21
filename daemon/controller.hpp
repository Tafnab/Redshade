// SPDX-License-Identifier: MIT
#pragma once
#include "core.hpp"
#include "ipc.hpp"
#include "preview.hpp"
#include "randr.hpp"
#include "suspension.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <poll.h>
#include <sstream>
#include <stdexcept>
#include <sys/signalfd.h>
#include <unistd.h>

namespace {
using Clock = std::chrono::steady_clock;

struct FD {
    int n;

    ~FD() {
        if (n >= 0) {
            close(n);
        }
    }
};

std::string color(const rs::Color& c) {
    std::ostringstream s;
    s << std::fixed << std::setprecision(0) << c.temp << " K, brightness " << std::setprecision(3)
      << c.brightness << ", gamma " << c.gamma.at(0) << ':' << c.gamma.at(1) << ':'
      << c.gamma.at(2);
    return s.str();
}

std::string hm(int v) {
    std::ostringstream s;
    s << std::setfill('0') << std::setw(2) << v / 60 << ':' << std::setw(2) << v % 60;
    return s.str();
}

std::string schedule(const rs::Settings& s) {
    if (s.solar) {
        std::ostringstream o;
        o << "solar, elevation " << s.lower() << " to " << s.upper() << " deg";
        return o.str();
    }
    return "fixed, dawn " + hm(s.dawn_start) + "-" + hm(s.dawn_end) + ", dusk " + hm(s.dusk_start) +
           "-" + hm(s.dusk_end);
}

rs::Config effective(const rs::Config& cfg, const std::map<std::string, bool>& overrides) {
    auto c = cfg;
    // Hide dormant profiles before applying session-only overrides.
    if (!c.independent) {
        c.monitors.clear();
        c.independent = true;
    }
    for (const auto& [n, v] : overrides) {
        auto s = cfg.for_output(n);
        s.enabled = v;
        c.monitors.insert_or_assign(n, s);
    }
    return c;
}

// Only the foreground controller owns the X connection and the control socket.
// CLI queries and config validation never construct this object.
template <class Display> class Controller {
    std::string path;
    rs::Config cfg;
    Display& display;
    rs::Adjustment adjustment;
    std::optional<rs::Preview> preview;

    void end_preview() {
        if (preview) {
            preview.reset();
            transition = true;
        }
    }

    rs::Config current_settings() {
        auto base = effective(cfg, overrides);
        return preview ? preview->overlay(base, adjustment.enabled()) : base;
    }

    bool transition = true;
    bool done = false;
    std::string last_error;
    std::string reload_result = "Initial configuration loaded";
    std::string control_result = "No commands yet";
    Clock::time_point started = Clock::now();
    unsigned long revision = 1;
    std::map<std::string, bool> overrides;

    // Parse and validate a replacement before retiring the live settings.
    // Timed suspension belongs to the session, so it survives configuration edits.
    bool reload() {
        try {
            auto candidate = rs::load(path);
            display.validate(candidate);
            cfg = std::move(candidate);
            end_preview();
            overrides.clear();
            ++revision;
            transition = true;
            reload_result = "Reloaded configuration (" + std::to_string(cfg.monitors.size()) +
                            " monitor sections)";
            std::cout << reload_result << std::endl;
            return true;
        } catch (const std::exception& e) {
            reload_result =
                "Reload rejected; keeping previous configuration: " + rs::field(e.what());
            std::cerr << reload_result << '\n';
            return false;
        }
    }

    void set_enabled(bool value) {
        end_preview();
        if (adjustment.enabled() != value) {
            transition = true;
        }
        adjustment.set_enabled(value);
        control_result = value ? "Enabled" : "Disabled";
        std::cout << control_result << std::endl;
    }

    // The protocol separates configured, requested, and effective enablement.
    // Gamma state is a snapshot, so a transition may still be in progress.
    std::string status_report() {
        const bool enabled = adjustment.enabled();
        std::ostringstream report;
        auto outputs = display.outputs();
        auto current = current_settings();
        auto wall = std::time(nullptr);
        report << "OK\tstatus-v1\nMETA\tVersion\t1.0\nMETA\tPID\t" << getpid()
               << "\nMETA\tBackend\tX11 / XRandR\nMETA\tDISPLAY\t"
               << rs::field(getenv("DISPLAY") ? getenv("DISPLAY") : "")
               << "\nMETA\tUptime (seconds)\t"
               << std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - started).count()
               << "\nMETA\tConfiguration\t" << rs::field(path) << "\nMETA\tRevision\t" << revision
               << "\nMETA\tReload result\t" << reload_result << "\nMETA\tLast control\t"
               << control_result << "\nMETA\tUpdate error\t"
               << (last_error.empty() ? "None" : rs::field(last_error)) << "\nMETA\tMonitor mode\t"
               << (cfg.independent ? "Independent" : "Common") << "\nMETA\tPreview\t"
               << (preview ? preview->period + " / " + preview->output : "Off")
               << "\nMETA\tGlobal enabled\t" << enabled
               << "\nMETA\tSuspension remaining (seconds)\t" << adjustment.remaining(Clock::now())
               << "\nMETA\tConnected active outputs\t" << outputs.size() << "\nMETA\tCommon day\t"
               << color(cfg.defaults.day) << "\nMETA\tCommon night\t" << color(cfg.defaults.night)
               << "\nMETA\tCommon schedule\t" << schedule(cfg.defaults)
               << "\nMETA\tCommon enabled\t" << cfg.defaults.enabled
               << "\nMETA\tCommon fade / preserve\t" << cfg.defaults.fade << " / "
               << cfg.defaults.preserve << '\n';
        auto location = [&](const rs::Settings& profile) {
            if (profile.location < 0) {
                return std::string("System clock, no location");
            }
            const auto& place = current.locations.at(profile.location);
            std::ostringstream description;
            description << place.name << " (" << place.lat << ", " << place.lon << ", "
                        << place.zone << ")";
            return description.str();
        };
        report << "META\tCommon location\t" << location(cfg.defaults) << '\n';
        for (const auto& output : outputs) {
            const auto& profile = current.for_output(output.name);
            auto override_entry = overrides.find(output.name);
            report << "MON\t" << rs::field(output.name) << '\t' << output.crtc << '\t'
                   << cfg.for_output(output.name).enabled << '\t' << profile.enabled << '\t'
                   << ((enabled || preview.has_value()) && profile.enabled) << '\t'
                   << (preview && preview->applies(output.name) ? "preview"
                       : override_entry == overrides.end()      ? "config"
                                                                : "temporary")
                   << '\t' << output.state << '\t' << color(rs::target(profile, current, wall))
                   << '\t' << color(profile.day) << '\t' << color(profile.night) << '\t'
                   << schedule(profile) << ", " << location(profile) << '\t' << profile.fade << '\t'
                   << profile.preserve << '\n';
        }
        return report.str();
    }

    std::string control_output(const std::string& request) {
        // Resolve a monitor name at command time because hotplug can reassign CRTCs.
        const auto split = request.find(' ');
        if (split == request.npos) {
            throw std::runtime_error("unknown command");
        }
        auto verb = request.substr(0, split), name = request.substr(split + 1);
        if (!rs::valid_output_name(name) ||
            (verb != "enable-monitor" && verb != "disable-monitor" && verb != "reset-monitor")) {
            throw std::runtime_error("invalid monitor command");
        }
        auto outs = display.outputs();
        unsigned long id = 0;
        bool found = false;
        for (const auto& v : outs) {
            if (v.name == name) {
                id = v.crtc;
                found = true;
            }
        }
        if (!found) {
            throw std::runtime_error("monitor not active");
        }
        auto candidate = overrides;
        // Cloned outputs share one ramp; always control the complete group.
        for (const auto& v : outs) {
            if (v.crtc == id) {
                if (verb == "reset-monitor") {
                    candidate.erase(v.name);
                } else {
                    candidate.insert_or_assign(v.name, verb == "enable-monitor");
                }
            }
        }
        if (candidate.size() > rs::max_monitors) {
            throw std::runtime_error("too many runtime overrides; reload configuration");
        }
        display.validate(effective(cfg, candidate));
        end_preview();
        overrides = std::move(candidate);
        transition = true;
        control_result = verb + " " + name;
        return "OK\t" + control_result + '\n';
    }

public:
    // Both GUI clients use this bounded command set. The short state request
    // deliberately avoids querying XRandR or constructing a full status report.
    std::string handle_command(const std::string& request) {
        if (request.rfind("preview ", 0) == 0) {
            auto candidate = rs::Preview::parse_request(request, display.outputs(), Clock::now());
            auto temporary = candidate.overlay(effective(cfg, overrides), adjustment.enabled());
            display.validate(temporary);
            // Acknowledge only after the hardware accepted the first write.
            transition = true;
            display.update(temporary, true, true);
            preview = std::move(candidate);
            transition = false;
            return "OK\tPreview started\n";
        }
        if (request.rfind("end-preview ", 0) == 0) {
            // An old dialog or timeout must not cancel a newer preview.
            if (preview && request.substr(12) == preview->token) {
                end_preview();
            }
            return "OK\tPreview released\n";
        }
        if (request == "state") {
            return "OK\t" + std::to_string(adjustment.enabled()) + "\t" +
                   std::to_string(adjustment.remaining(Clock::now())) + "\n";
        }
        if (request.rfind("suspend ", 0) == 0) {
            int minutes = rs::duration_minutes(request.substr(8));
            adjustment.suspend(minutes, Clock::now());
            end_preview();
            control_result = "Suspended for " + std::to_string(minutes) + " minutes";
            transition = true;
            return "OK\t" + control_result + "\n";
        }
        if (request == "status") {
            return status_report();
        }
        if (request == "reload") {
            bool accepted = reload();
            return std::string(accepted ? "OK\t" : "ERR\t") + reload_result + '\n';
        }
        if (request == "enable" || request == "disable" || request == "toggle") {
            set_enabled(request == "toggle" ? !adjustment.enabled() : request == "enable");
            return "OK\t" + control_result + '\n';
        }
        if (request == "stop") {
            done = true;
            return "OK\tStopping; restoring gamma\n";
        }

        return control_output(request);
    }

private:
    void handle_signals(int descriptor) {
        for (;;) {
            signalfd_siginfo s {};
            ssize_t n = read(descriptor, &s, sizeof(s));
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0 && errno == EAGAIN) {
                break;
            }
            if (n != static_cast<ssize_t>(sizeof(s))) {
                throw std::runtime_error("signal read failed");
            }
            if (s.ssi_signo == SIGTERM || s.ssi_signo == SIGINT) {
                done = true;
                break;
            }
            if (s.ssi_signo == SIGUSR1) {
                set_enabled(!adjustment.enabled());
            }
            if (s.ssi_signo == SIGHUP) {
                reload();
            }
        }
    }

public:
    Controller(std::string file, rs::Config initial, Display& backend)
        : path(std::move(file)), cfg(std::move(initial)), display(backend) {
        display.validate(cfg);
    }

    // Inject the monotonic instant so expiry and disconnection can be
    // checked without waiting on wall time or talking to a physical monitor.
    bool update_if_due(Clock::time_point now, bool due) {
        if (preview && now >= preview->until) {
            end_preview();
        }
        if (adjustment.expire(now)) {
            control_result = "Suspension ended";
            transition = true;
        }
        if (transition || due) {
            try {
                if (preview && preview->attached != rs::Preview::topology(display.outputs())) {
                    end_preview();
                }
                display.update(current_settings(), adjustment.enabled() || preview.has_value(),
                               transition);
                last_error.clear();
                transition = false;
            } catch (const std::exception& e) {
                if (last_error != e.what()) {
                    std::cerr << "Update rejected: " << e.what() << '\n';
                    last_error = e.what();
                }
                transition = false;
            }
            return true;
        }
        return false;
    }

    void run(const FD& fd, rs::ControlServer& server, bool verbose) {
        std::cout << "Ready, PID " << getpid() << std::endl;
        auto next_update = Clock::now(), next_client = Clock::now();
        constexpr auto update_period = std::chrono::milliseconds(250);
        constexpr auto client_period = std::chrono::milliseconds(50);
        // Clock expiry is independent of the settings window or tray lifetime.
        while (!done) {
            auto now = Clock::now();
            if (update_if_due(now, now >= next_update)) {
                next_update = now + update_period;
            }
            // Socket traffic must not accelerate periodic gamma updates or monopolize the loop.
            now = Clock::now();
            const bool accept_ready = now >= next_client;
            auto wake = accept_ready ? next_update : std::min(next_update, next_client);
            auto remaining = std::chrono::ceil<std::chrono::milliseconds>(wake - now).count();
            int wait_ms = static_cast<int>(std::max<decltype(remaining)>(0, remaining));
            pollfd p[2] = { { fd.n, POLLIN, 0 },
                            { accept_ready ? server.descriptor() : -1, POLLIN, 0 } };
            int rc = poll(p, 2, wait_ms);
            if (rc < 0) {
                if (errno == EINTR) {
                    continue;
                }
                throw std::runtime_error("poll failed");
            }
            if (p[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                throw std::runtime_error("signal fd failed");
            }
            if (p[0].revents & POLLIN) {
                handle_signals(fd.n);
            }
            if (!done && (p[1].revents & POLLIN)) {
                next_client = Clock::now() + client_period;
                server.service([this](const std::string& command) {
                    return handle_command(command);
                });
            }
        }

        if (verbose) {
            std::cout << "Restoring original gamma ramps\n";
        }
        display.restore();
    }
};
} // namespace
