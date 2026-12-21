// SPDX-License-Identifier: MIT
#pragma once

#include "core.hpp"
#include "ipc.hpp"
#include "suspension.hpp"
#include <filesystem>
#include <functional>
#include <optional>

namespace editor {
using rs::Config;
using rs::Location;
using rs::Settings;
using std::string;

struct Output {
    string name;
    unsigned long crtc;
};

string trim(const string& text);
std::vector<string> zones();
using rs::initial_settings;
void select_location(Settings& settings, int index);
void move_location(Config& config, int index, int delta);
void remove_location(Config& config, int index);
void prepare_outputs(Config& config, const std::vector<Output>& outputs);
string encode(const Config& config);
string preview_command(const Settings& settings, bool night, const string& connector,
                       const string& token);
void set_autostart(bool enabled);

// A missing file and an existing empty (therefore invalid) file are different.
// Keep the exact bytes read so Apply can detect changes by another editor.
class Document {
public:
    const std::filesystem::path path = rs::config_path();
    Config open();
    void save(const Config& draft);

private:
    std::optional<string> original;
    bool ready = false;
};

// The client can talk to a running
// controller or display a temporary local countdown if none is listening.
class Control {
public:
    using Clock = rs::Adjustment::Clock;
    using Time = Clock::time_point;
    using Send = std::function<string(const string&)>;

    explicit Control(Send transport = rs::request) : send(std::move(transport)) {
    }

    void sync(Time now);
    string act(const string& verb, int minutes, Time now);
    int remaining(Time now) const;

    bool suspended() const {
        return deadline.has_value();
    }

    bool online() const {
        return connected;
    }

private:
    Send send;
    bool connected = false;
    std::optional<Time> deadline;
};
} // namespace editor
