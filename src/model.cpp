// SPDX-License-Identifier: MIT
#include "model.hpp"
#include "session.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace editor {
namespace fs = std::filesystem;

namespace {

[[noreturn]] void fail(const string& message) {
    throw std::runtime_error(message);
}

template <class Change> void each_profile(Config& config, Change change) {
    change(config.defaults);
    for (auto& [name, settings] : config.monitors) {
        change(settings);
    }
}

// Emit ordinary decimal notation, even for small negative coordinates.
// Parsing and formatting must be independent of the GTK user's locale.
string decimal(double value) {
    if (!std::isfinite(value)) {
        fail("A numerical value is invalid.");
    }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(12) << value;
    string text = out.str();
    text.erase(text.find_last_not_of('0') + 1);
    if (text.back() == '.') {
        text.pop_back();
    }
    return text;
}

string clock_text(int minutes) {
    if (minutes < 0 || minutes >= 1440) {
        fail("Time is outside 00:00–23:59.");
    }
    std::ostringstream out;
    out << std::setfill('0') << std::setw(2) << minutes / 60 << ':' << std::setw(2) << minutes % 60;
    return out.str();
}

void write_color(std::ostream& out, const rs::Color& color, const string& period) {
    out << "temp-" << period << "=" << decimal(color.temp) << "\n";
    out << "brightness-" << period << "=" << decimal(color.brightness) << "\n";
    out << "gamma-" << period << "=" << decimal(color.gamma.at(0)) << ":"
        << decimal(color.gamma.at(1)) << ":" << decimal(color.gamma.at(2)) << "\n";
}

void write_profile(std::ostream& out, const Settings& settings) {
    write_color(out, settings.day, "day");
    write_color(out, settings.night, "night");
    out << "enabled=" << settings.enabled << "\n"
        << "fade=" << settings.fade << "\n"
        << "preserve=" << settings.preserve << "\n"
        << "link-gamma=" << settings.link << "\n"
        << "schedule=" << (settings.solar ? "solar" : "fixed") << "\n"
        << "location=" << (settings.location < 0 ? "none" : std::to_string(settings.location + 1))
        << "\n"
        << "dawn-time=" << clock_text(settings.dawn_start) << "-" << clock_text(settings.dawn_end)
        << "\n"
        << "dusk-time=" << clock_text(settings.dusk_start) << "-" << clock_text(settings.dusk_end)
        << "\n"
        << "custom-elevations=" << settings.custom << "\n"
        << "elevation-high=" << decimal(settings.high) << "\n"
        << "elevation-low=" << decimal(settings.low) << "\n";
}

std::optional<string> existing(const fs::path& path) {
    const auto status = fs::symlink_status(path);
    if (status.type() == fs::file_type::not_found) {
        return std::nullopt;
    }
    if (!fs::is_regular_file(status)) {
        fail("The Redshade configuration must be a regular file.");
    }
    return rs::read_config(path.string());
}

// Lock the directory, not the target inode, because rename replaces the inode.
// The lock lasts for the conflict check and replacement only and leaves no file.
class Directory {
public:
    explicit Directory(const fs::path& path) {
        fs::create_directories(path.parent_path());
        if (::mkdir(path.c_str(), 0700) < 0 && errno != EEXIST) {
            fail("Cannot create " + path.string());
        }
        fd = ::open(path.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        struct stat info {};
        if (fd < 0 || fstat(fd, &info) != 0 || info.st_uid != geteuid() ||
            (info.st_mode & (S_IWGRP | S_IWOTH)) != 0 || flock(fd, LOCK_EX | LOCK_NB) != 0) {
            if (fd >= 0) {
                ::close(fd);
            }
            fail("The Redshade directory is busy, unsafe or inaccessible.");
        }
    }

    ~Directory() {
        ::close(fd);
    }

    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;
    int fd = -1;
};

// Write the complete configuration next to its destination. Until rename
// succeeds a failed or interrupted write cannot truncate the previous file.
void replace(const fs::path& path, const string& contents, const std::optional<string>& expected) {
    Directory directory(path.parent_path());
    if (existing(path) != expected) {
        fail("The file changed on disk. Use Revert to load it before saving.");
    }
    string temporary = path.string() + ".tmp.XXXXXX";
    int fd = ::mkostemp(temporary.data(), O_CLOEXEC);
    if (fd < 0) {
        fail("Cannot create a temporary file in " + path.parent_path().string());
    }
    try {
        if (fchmod(fd, 0600) != 0) {
            fail("Cannot set private file permissions.");
        }
        std::size_t written = 0;
        while (written < contents.size()) {
            auto n = ::write(fd, contents.data() + written, contents.size() - written);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                fail("Cannot write the configuration.");
            }
            written += static_cast<std::size_t>(n);
        }
        if (::fsync(fd) != 0) {
            fail("Cannot flush the configuration.");
        }
        int rc = ::close(fd);
        fd = -1;
        if (rc != 0) {
            fail("Cannot close the configuration file.");
        }
        if (existing(path) != expected) {
            fail("Concurrent edit detected. Use Revert to load the file.");
        }
        if (::rename(temporary.c_str(), path.c_str()) != 0) {
            fail("Cannot replace " + path.string());
        }
        if (::fsync(directory.fd) != 0) {
            fail("Configuration replaced, but directory sync failed. Reopen before saving.");
        }
    } catch (...) {
        if (fd >= 0) {
            ::close(fd);
        }
        ::unlink(temporary.c_str());
        throw;
    }
}

void check_reply(const string& reply) {
    if (reply.rfind("ERR\t", 0) == 0) {
        fail(trim(reply.substr(4)));
    }
    if (reply.rfind("OK\t", 0) != 0) {
        fail("Unexpected response from redshaded.");
    }
}

} // namespace

string trim(const string& text) {
    auto first = text.find_first_not_of(" \t\n\r");
    if (first == string::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t\n\r") - first + 1);
}

std::vector<string> zones() {
    std::set<string> unique { "UTC" };
    std::ifstream input("/usr/share/zoneinfo/zone.tab");
    string line;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#') {
            continue;
        }
        std::istringstream fields(line);
        string country, coordinates, zone;
        if (fields >> country >> coordinates >> zone) {
            unique.insert(zone);
        }
    }
    std::vector<string> result { "system" };
    result.insert(result.end(), unique.begin(), unique.end());
    return result;
}

void select_location(Settings& settings, int index) {
    settings.location = index;
    if (index < 0 && settings.solar) {
        settings.solar = false;
        if (!rs::valid_intervals(settings)) {
            auto fallback = initial_settings();
            settings.dawn_start = fallback.dawn_start;
            settings.dawn_end = fallback.dawn_end;
            settings.dusk_start = fallback.dusk_start;
            settings.dusk_end = fallback.dusk_end;
        }
    }
}

void move_location(Config& config, int index, int delta) {
    if (index < 0 || index >= static_cast<int>(config.locations.size()) ||
        (delta != 1 && delta != -1)) {
        return;
    }
    int next = index + delta;
    if (next < 0 || next >= static_cast<int>(config.locations.size())) {
        return;
    }
    std::swap(config.locations.at(index), config.locations.at(next));
    // A selection follows the location, including in disconnected profiles.
    each_profile(config, [&](Settings& settings) {
        if (settings.location == index) {
            settings.location = next;
        } else if (settings.location == next) {
            settings.location = index;
        }
    });
}

void remove_location(Config& config, int index) {
    if (index < 0 || index >= static_cast<int>(config.locations.size())) {
        return;
    }
    config.locations.erase(config.locations.begin() + index);
    each_profile(config, [&](Settings& settings) {
        if (settings.location == index) {
            select_location(settings, -1);
        } else if (settings.location > index) {
            --settings.location;
        }
    });
}

void prepare_outputs(Config& config, const std::vector<Output>& outputs) {
    config.independent = true;
    std::map<unsigned long, string> owners;
    for (const auto& output : outputs) {
        if (!rs::valid_output_name(output.name)) {
            fail("Unsupported XRandR output name.");
        }
        config.monitors.try_emplace(output.name, config.defaults);
        auto [entry, created] = owners.emplace(output.crtc, output.name);
        if (!created &&
            !rs::same(config.monitors.at(entry->second), config.monitors.at(output.name))) {
            fail("Mirrored outputs " + entry->second + " and " + output.name +
                 " need identical settings.");
        }
    }
}

string encode(const Config& config) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "; Redshade user settings. Each output inherits the defaults below.\n"
        << "[redshade]\n"
        << "adjustment-method=" << (config.automatic_method ? "auto" : "randr") << "\n"
        << "independent=" << config.independent << "\n"
        << "start-at-login=" << config.start_at_login << "\n";
    write_profile(out, config.defaults);
    for (const auto& [name, settings] : config.monitors) {
        if (!rs::valid_output_name(name)) {
            fail("Invalid monitor name.");
        }
        out << "\n[monitor:" << name << "]\n";
        write_profile(out, settings);
    }
    std::size_t number = 0;
    for (const auto& place : config.locations) {
        if (place.name.find_first_of("\r\n\t") != string::npos || trim(place.name) != place.name ||
            !rs::valid_zone(place.zone)) {
            fail("Invalid location name or time zone.");
        }
        out << "\n[location:" << ++number << "]\n"
            << "name=" << place.name << "\nzone=" << place.zone << "\nlat=" << decimal(place.lat)
            << "\nlon=" << decimal(place.lon) << "\n";
    }
    return out.str();
}

string preview_command(const Settings& settings, bool night, const string& connector,
                       const string& token) {
    if (!connector.empty() && !rs::valid_output_name(connector)) {
        fail("Invalid output.");
    }
    const auto& color = night ? settings.night : settings.day;
    return "preview " + token + (night ? " night " : " day ") +
           (connector.empty() ? "*" : connector) + " " + decimal(color.temp) + " " +
           decimal(color.brightness) + " " + decimal(color.gamma.at(0)) + ":" +
           decimal(color.gamma.at(1)) + ":" + decimal(color.gamma.at(2)) + " " +
           (settings.preserve ? "1" : "0");
}

void set_autostart(bool enabled) {
    // XDG autostart is per user. Only replace entries we created ourselves.
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const fs::path config = xdg && xdg[0] == '/'
                                ? fs::path(xdg)
                                : fs::path(rs::config_path()).parent_path().parent_path();
    const auto path = config / "autostart" / "redshade.desktop";
    const string marker = "X-Redshade-Managed=true\n";
    auto old = existing(path);
    if (old && old->find("\n" + marker) == string::npos) {
        fail("Autostart entry belongs to another application: " + path.string());
    }
    if (!enabled) {
        if (old) {
            Directory directory(path.parent_path());
            if (existing(path) != old || unlinkat(directory.fd, "redshade.desktop", 0) != 0) {
                fail("Cannot remove the Redshade login entry.");
            }
        }
        return;
    }
    // Exec has desktop-entry escaping rules, distinct from shell quoting.
    auto executable = rs::sibling("redshade-gtk").string();
    if (executable.find_first_of("\r\n\t\\\"`$%") != string::npos ||
        !g_utf8_validate(executable.c_str(), -1, nullptr) ||
        access(executable.c_str(), X_OK) != 0) {
        fail("Install redshade-gtk alongside redshade in a standard application directory.");
    }
    const string entry = "[Desktop Entry]\nType=Application\nName=Redshade\nIcon=redshade\n"
                         "Terminal=false\n" +
                         marker + "Exec=\"" + executable + "\" --start\n";
    if (old != entry) {
        replace(path, entry, old);
    }
}

Config Document::open() {
    auto bytes = existing(path);
    Config parsed;
    if (bytes) {
        parsed = rs::parse(*bytes);
    } else {
        parsed.defaults = initial_settings();
        parsed.automatic_method = true;
    }
    original = std::move(bytes);
    ready = true;
    return parsed;
}

void Document::save(const Config& draft) {
    if (!ready) {
        fail("Fix the unreadable configuration and select Revert before saving.");
    }
    auto bytes = encode(draft);
    // The editor and daemon use the exact same validator. Never replace a file
    // with a candidate the daemon could not parse.
    (void)rs::parse(bytes);
    replace(path, bytes, original);
    original = std::move(bytes);
}

int Control::remaining(Time now) const {
    if (!deadline || *deadline <= now) {
        return 0;
    }
    return static_cast<int>(std::chrono::ceil<std::chrono::seconds>(*deadline - now).count());
}

void Control::sync(Time now) {
    try {
        auto reply = send("state");
        check_reply(reply);
        if (reply.size() < 7 || reply.at(4) != '\t' || reply.back() != '\n' ||
            (reply.at(3) != '1' && reply.at(3) != '0')) {
            fail("Invalid control state.");
        }
        const char* end = reply.data() + reply.size() - 1;
        int seconds = 0;
        const auto result = std::from_chars(reply.data() + 5, end, seconds);
        if (result.ec != std::errc {} || result.ptr != end || seconds < 0 || seconds > 7200) {
            fail("Invalid suspension time.");
        }
        connected = true;
        if (seconds > 0) {
            deadline = now + std::chrono::seconds(seconds);
        } else {
            deadline.reset();
        }
    } catch (const rs::Offline&) {
        // A standalone countdown only belongs to this editor session. Never
        // send an automatic enable command to a daemon that appeared later.
        if (connected || remaining(now) == 0) {
            deadline.reset();
        }
        connected = false;
    }
}

string Control::act(const string& verb, int minutes, Time now) {
    string command = verb;
    if (verb == "suspend") {
        rs::duration_minutes(std::to_string(minutes));
        command += " " + std::to_string(minutes);
    } else if (verb != "disable" && verb != "enable" && verb != "stop") {
        fail("Unknown control.");
    }
    string message;
    try {
        string reply = send(command);
        check_reply(reply);
        connected = verb != "stop";
        message = trim(reply.substr(3));
    } catch (const rs::Offline&) {
        connected = false;
        if (verb == "suspend") {
            message = "Local timer only. The daemon is stopped and the display is unchanged.";
        } else if (deadline) {
            message = "Local timer cancelled. The daemon is stopped.";
        } else {
            message = "Daemon stopped. No display changes were made.";
        }
    }
    // Change the label only on an acknowledged request or an explicit offline
    // action. A timeout or refusal must not claim that the daemon suspended.
    if (verb == "suspend") {
        deadline = now + std::chrono::minutes(minutes);
    } else {
        deadline.reset();
    }
    return message;
}

} // namespace editor
