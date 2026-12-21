// SPDX-License-Identifier: MIT
#pragma once
#include "ipc.hpp"
#include "randr.hpp"
#include <algorithm>
#include <chrono>
#include <optional>
#include <sstream>

namespace rs {
// A preview owns only a temporary color and a snapshot of active connectors.
// It never mutates the saved schedule or the master's suspension deadline.
struct Preview {
    using Clock = std::chrono::steady_clock;
    std::string token, period, output;
    Settings profile;
    std::map<std::string, unsigned long> attached;
    Clock::time_point until;

    static auto topology(const std::vector<OutputStatus>& outputs) {
        std::map<std::string, unsigned long> result;
        for (const auto& item : outputs) {
            result.emplace(item.name, item.crtc);
        }
        return result;
    }

    static Preview parse_request(const std::string& message,
                                 const std::vector<OutputStatus>& outputs, Clock::time_point now) {
        Preview preview;
        std::istringstream in(message);
        std::string command, temp, brightness, gamma, preserve, extra;
        if (!(in >> command >> preview.token >> preview.period >> preview.output >> temp >>
              brightness >> gamma >> preserve) ||
            in >> extra || command != "preview" || preview.token.size() != 36 ||
            preview.token.find_first_not_of("0123456789abcdef-") != std::string::npos ||
            (preview.period != "day" && preview.period != "night") ||
            (preview.output != "*" && !valid_output_name(preview.output)) ||
            (preserve != "0" && preserve != "1")) {
            throw std::runtime_error("Invalid preview parameters.");
        }
        // Reuse the strict parser, including all temperature and RGB bounds.
        preview.profile = parse("[redshade]\ntemp-day=" + temp + "\nbrightness=" + brightness +
                                "\ngamma=" + gamma + "\npreserve=" + preserve + "\n")
                              .defaults;
        preview.profile.night = preview.profile.day;
        preview.profile.fade = false;
        preview.attached = topology(outputs);
        if (outputs.empty() || (preview.output != "*" && !preview.attached.count(preview.output))) {
            throw std::runtime_error("Preview requires an active output.");
        }
        if (preview.output != "*") {
            for (const auto& item : outputs) {
                if (item.name != preview.output &&
                    item.crtc == preview.attached.at(preview.output)) {
                    throw std::runtime_error(
                        "Mirrored outputs share a gamma table. Preview Common instead.");
                }
            }
        }
        preview.until = now + std::chrono::seconds(20);
        return preview;
    }

    bool applies(const std::string& name) const {
        return attached.count(name) && (output == "*" || output == name);
    }

    Config overlay(const Config& current, bool enabled) const {
        auto result = current;
        result.monitors.clear();
        result.independent = true;
        result.defaults.enabled = false;
        for (const auto& [name, id] : attached) {
            auto base = current.for_output(name);
            base.enabled = enabled && base.enabled;
            result.monitors.emplace(name, applies(name) ? profile : base);
        }
        return result;
    }
};
} // namespace rs
