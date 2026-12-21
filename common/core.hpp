#pragma once

#include <array>
#include <cstdint>
#include <ctime>
#include <map>
#include <string>
#include <vector>

namespace rs {
constexpr std::size_t max_monitors = 255, max_ramp = 65536, max_file = 262144;
constexpr int max_locations = 256;
using RGB = std::array<double, 3>;
using Ramp = std::array<std::vector<std::uint16_t>, 3>;

struct Location {
    std::string name;
    std::string zone = "system";
    double lat = 0, lon = 0;
};

struct Color {
    double temp = 6500, brightness = 1;
    RGB gamma { 1, 1, 1 };
};

// Settings are complete after parsing. Monitor sections inherit the defaults
// once, before their own keys are applied, irrespective of file order.
struct Settings {
    Color day {}, night { 4500, 1, { 1, 1, 1 } };
    bool enabled = true, fade = true, preserve = true;
    bool solar = false, custom = false, link = true;
    int location = -1; // Zero-based in memory. -1 means no selected location.
    int dawn_start = 360, dawn_end = 420, dusk_start = 1080, dusk_end = 1140;
    double high = 3, low = -6;

    double upper() const {
        return custom ? high : 3;
    }

    double lower() const {
        return custom ? low : -6;
    }
};

struct Config {
    Settings defaults;
    std::map<std::string, Settings> monitors;
    std::vector<Location> locations;
    bool independent = false;
    bool start_at_login = true;
    bool automatic_method = false;
    const Settings& for_output(const std::string& name) const;
};

Settings initial_settings();
std::string config_path();
bool valid_zone(const std::string& name);
bool valid_intervals(const Settings& settings);
std::string read_config(const std::string& path);
Config parse(const std::string& text);
Config load(const std::string& path);
Color target(const Settings&, const Config&, std::time_t);
Color mix(const Color&, const Color&, double);
Ramp transform(const Ramp&, const Color&, bool preserve);
Ramp blend(const Ramp&, const Ramp&, double);
Ramp linear(std::size_t n);
bool same(const Settings&, const Settings&);
std::string safe_label(const std::string&);
} // namespace rs
