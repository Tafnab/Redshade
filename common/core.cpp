#include "core.hpp"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <locale>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <tuple>
#include <unistd.h>

namespace rs {
namespace {
[[noreturn]] void fail(const std::string& s) {
    throw std::runtime_error(s);
}

std::string trim(const std::string& s) {
    auto a = s.find_first_not_of(" \t");
    if (a == s.npos) {
        return {};
    }
    return s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

bool valid_name(const std::string& s) {
    return !s.empty() && s.size() <= 128 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_' || c == '.' || c == ':';
    });
}

double num(const std::string& s, double lo, double hi) {
    if (s.empty() || s.size() > 32 || !std::all_of(s.begin(), s.end(), [](char c) {
            return (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+';
        })) {
        fail("invalid decimal");
    }
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    double v = 0;
    in >> std::noskipws >> v;
    if (!in || !in.eof() || !std::isfinite(v) || v < lo || v > hi) {
        fail("decimal outside permitted range");
    }
    return v;
}

int integer(const std::string& s, int lo, int hi) {
    int v = 0;
    auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc {} || r.ptr != s.data() + s.size() || v < lo || v > hi) {
        fail("integer outside permitted range");
    }
    return v;
}

bool flag(const std::string& s) {
    return integer(s, 0, 1) != 0;
}

RGB gamma(const std::string& s) {
    auto a = s.find(':');
    if (a == s.npos) {
        double n = num(s, 0.1, 10);
        return { n, n, n };
    }
    auto b = s.find(':', a + 1);
    if (b == s.npos || s.find(':', b + 1) != s.npos) {
        fail("gamma requires one or three numbers");
    }
    return { num(s.substr(0, a), .1, 10), num(s.substr(a + 1, b - a - 1), .1, 10),
             num(s.substr(b + 1), .1, 10) };
}

int clockmin(const std::string& s) {
    auto a = s.find(':');
    if (a == s.npos || a < 1 || a > 2 || s.size() != a + 3) {
        fail("expected HH:MM");
    }
    return 60 * integer(s.substr(0, a), 0, 23) + integer(s.substr(a + 1), 0, 59);
}

std::pair<int, int> interval(const std::string& s) {
    auto a = s.find('-');
    if (a == s.npos) {
        int n = clockmin(s);
        return { n, n };
    }
    return { clockmin(s.substr(0, a)), clockmin(s.substr(a + 1)) };
}

using Fields = std::map<std::string, std::pair<std::string, std::size_t>>;

// First resolve aliases, then validate the settings that affect this schedule.
// Dormant times and thresholds are retained for the next switch of schedule.
void apply_fields(Settings& profile, const Fields& fields) {
    if (fields.count("elevation-low") || fields.count("elevation-high")) {
        profile.custom = true;
    }
    // Common aliases are applied before day/night overrides, independent of line order.
    for (const auto& [key, entry] : fields) {
        try {
            const auto& value = entry.first;
            if (key == "temp-day") {
                profile.day.temp = integer(value, 1000, 25000);
            } else if (key == "temp-night") {
                profile.night.temp = integer(value, 1000, 25000);
            } else if (key == "brightness") {
                profile.day.brightness = profile.night.brightness = num(value, .1, 1);
            } else if (key == "brightness-day") {
                profile.day.brightness = num(value, .1, 1);
            } else if (key == "brightness-night") {
                profile.night.brightness = num(value, .1, 1);
            } else if (key == "gamma") {
                profile.day.gamma = profile.night.gamma = gamma(value);
            } else if (key == "gamma-day") {
                profile.day.gamma = gamma(value);
            } else if (key == "gamma-night") {
                profile.night.gamma = gamma(value);
            } else if (key == "location") {
                profile.location = value == "none" ? -1 : integer(value, 1, max_locations) - 1;
            } else if (key == "link-gamma") {
                profile.link = flag(value);
            } else if (key == "custom-elevations") {
                profile.custom = flag(value);
            } else if (key == "enabled") {
                profile.enabled = flag(value);
            } else if (key == "fade") {
                profile.fade = flag(value);
            } else if (key == "preserve") {
                profile.preserve = flag(value);
            } else if (key == "schedule") {
                if (value == "solar") {
                    profile.solar = true;
                } else if (value == "fixed") {
                    profile.solar = false;
                } else {
                    fail("schedule must be fixed or solar");
                }
            } else if (key == "dawn-time") {
                std::tie(profile.dawn_start, profile.dawn_end) = interval(value);
            } else if (key == "dusk-time") {
                std::tie(profile.dusk_start, profile.dusk_end) = interval(value);
            } else if (key == "elevation-high") {
                profile.high = num(value, -90, 90);
            } else if (key == "elevation-low") {
                profile.low = num(value, -90, 90);
            } else {
                fail("unknown or misplaced setting");
            }
        } catch (const std::exception& e) {
            fail("line " + std::to_string(entry.second) + ": " + key + ": " + e.what());
        }
    }
    // A linked control must never overwrite an imported RGB triple.
    for (const auto& channels : { profile.day.gamma, profile.night.gamma }) {
        if (channels.at(0) != channels.at(1) || channels.at(1) != channels.at(2)) {
            profile.link = false;
        }
    }
    if (profile.custom && profile.solar && profile.high <= profile.low) {
        fail("elevation-high must exceed elevation-low");
    }
    if (!profile.solar && !valid_intervals(profile)) {
        fail("Overlapping or unordered dawn/dusk intervals.");
    }
}

void validate_color(const Color& c) {
    if (!std::isfinite(c.temp) || c.temp < 1000 || c.temp > 25000 || !std::isfinite(c.brightness) ||
        c.brightness < .1 || c.brightness > 1) {
        fail("color outside range");
    }
    for (double g : c.gamma) {
        if (!std::isfinite(g) || g < .1 || g > 10) {
            fail("gamma outside range");
        }
    }
}

std::size_t ramp_size(const Ramp& r) {
    auto n = r.at(0).size();
    if (n < 2 || n > max_ramp || r.at(1).size() != n || r.at(2).size() != n) {
        fail("invalid gamma ramp dimensions");
    }
    return n;
}

constexpr double pi = 3.14159265358979323846;

double elevation(std::time_t instant, double lat, double lon) {
    // Days since the J2000 epoch (Jan 1, 2000 at 12:00 UTC).
    // Convert solar longitude into equatorial coordinates, then rotate
    // to the local horizon. The altitude is geometric, without refraction.
    const double days = static_cast<double>(instant) / 86400.0 - 10957.5;
    auto radians = [](double x) {
        return x * pi / 180;
    };
    double mean_anomaly = radians(std::remainder(357.529 + 0.98560028 * days, 360.0));
    double ecliptic_longitude =
        radians(std::remainder(280.459 + 0.98564736 * days + 1.915 * std::sin(mean_anomaly) +
                                   .020 * std::sin(2 * mean_anomaly),
                               360.0));
    double obliquity = radians(23.439 - .00000036 * days);
    double right_ascension = std::atan2(std::cos(obliquity) * std::sin(ecliptic_longitude),
                                        std::cos(ecliptic_longitude));
    double declination =
        std::asin(std::clamp(std::sin(obliquity) * std::sin(ecliptic_longitude), -1., 1.));
    double hour_angle =
        radians(std::remainder(280.46061837 + 360.98564736629 * days + lon, 360.0)) -
        right_ascension;
    double sine_altitude = std::sin(radians(lat)) * std::sin(declination) +
                           std::cos(radians(lat)) * std::cos(declination) * std::cos(hour_angle);
    return std::asin(std::clamp(sine_altitude, -1., 1.)) * 180 / pi;
}

// Independently evaluated Planck spectrum and analytic CIE 1931 observer.
// Mathematical fit coefficients: Wyman, Sloan, Shirley, JCGT 2(2), 2013, Eq. 4.
// https://jcgt.org/published/0002/02/01/ . XYZ-to-linear-sRGB: IEC 61966-2-1.
double lobe(double wavelength, double center, double left, double right) {
    const double q = (wavelength - center) * (wavelength < center ? left : right);
    return std::exp(-0.5 * q * q);
}

RGB spectrum(double temperature) {
    // Integrate against the three observer curves at 5 nm intervals.
    // Planck power uses micrometres. The common scale cancels when we
    // normalize the XYZ vector by its luminance, Y.
    RGB xyz {};
    for (int nm = 380; nm <= 780; nm += 5) {
        const double w = static_cast<double>(nm), u = w / 1000.;
        const double power = 1. / (std::pow(u, 5) * std::expm1(14387.76877 / (u * temperature)));
        const RGB cmf { .362 * lobe(w, 442., .0624, .0374) + 1.056 * lobe(w, 599.8, .0264, .0323) -
                            .065 * lobe(w, 501.1, .0490, .0382),
                        .821 * lobe(w, 568.8, .0213, .0247) + .286 * lobe(w, 530.9, .0613, .0322),
                        1.217 * lobe(w, 437., .0845, .0278) + .681 * lobe(w, 459., .0385, .0725) };
        for (std::size_t j = 0; j < xyz.size(); ++j) {
            xyz.at(j) += power * cmf.at(j);
        }
    }
    const double x = xyz.at(0) / xyz.at(1), z = xyz.at(2) / xyz.at(1);
    return { 3.2406 * x - 1.5372 - .4986 * z, -.9689 * x + 1.8758 + .0415 * z,
             .0557 * x - .2040 + 1.0570 * z };
}

RGB white(double t) {
    // Define 6500 K as the identity correction. Dividing by the largest
    // gain prevents clipping the brightest channel on either side of neutral.
    static const RGB neutral = spectrum(6500.);
    RGB rgb = spectrum(t);
    for (std::size_t j = 0; j < rgb.size(); ++j) {
        rgb.at(j) = std::max(0., rgb.at(j) / neutral.at(j));
    }
    const double peak = *std::max_element(rgb.begin(), rgb.end());
    if (!(peak > 0.) || !std::isfinite(peak)) {
        fail("invalid whitepoint");
    }
    // Gamma ramp values represent encoded channel levels, not linear radiance.
    for (auto& v : rgb) {
        v = std::clamp(v / peak, 0., 1.);
        v = v <= .0031308 ? 12.92 * v : 1.055 * std::pow(v, 1. / 2.4) - .055;
    }
    return rgb;
}
} // namespace

const Settings& Config::for_output(const std::string& n) const {
    auto it = monitors.find(n);
    return !independent || it == monitors.end() ? defaults : it->second;
}

std::string safe_label(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (out.size() >= 128) {
            break;
        }
        out += (c >= 32 && c <= 126) ? static_cast<char>(c) : '?';
    }
    return out;
}

Settings initial_settings() {
    // Retain the configurator's previous defaults on first use.
    Settings settings;
    settings.day = { 6600, 1, { 1.2, 1.2, 1.2 } };
    settings.night = { 3500, .8, { 1, 1, 1 } };
    settings.dawn_end = 465;
    settings.dusk_start = 1115;
    settings.dusk_end = 1215;
    settings.high = 20;
    settings.low = -20;
    return settings;
}

std::string config_path() {
    const char* home = std::getenv("HOME");
    if (!home || *home != '/') {
        fail("An absolute HOME directory is required.");
    }
    return (std::filesystem::path(home) / ".config" / "redshade" / "redshade.conf").string();
}

bool valid_zone(const std::string& zone) {
    if (zone == "system") {
        return true;
    }
    if (zone.empty() || zone.size() > 128 || zone.front() == '/' || zone.find("..") != zone.npos ||
        zone.find_first_not_of(
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_+/-") != zone.npos) {
        return false;
    }
    std::error_code error;
    auto path = std::filesystem::path("/usr/share/zoneinfo") / zone;
    if (!std::filesystem::is_regular_file(path, error)) {
        return false;
    }
    // Only compiled tzdata files are allowed. A zone name never becomes a command.
    std::ifstream input(path, std::ios::binary);
    char magic[4] {};
    if (!input.read(magic, 4) || std::string(magic, 4) != "TZif") {
        return false;
    }
    auto* tz = g_time_zone_new_identifier(zone.c_str());
    if (!tz) {
        return false;
    }
    g_time_zone_unref(tz);
    return true;
}

bool valid_intervals(const Settings& p) {
    // Measure the four milestones from dawn so overnight schedules remain possible.
    const auto delta = [&](int t) {
        return (t - p.dawn_start + 1440) % 1440;
    };
    return delta(p.dawn_end) < delta(p.dusk_start) && delta(p.dusk_start) <= delta(p.dusk_end);
}

namespace {
using Sections = std::map<std::string, Fields>;

// Collect bounded input first. No field can affect the live configuration until
// the entire document, including disconnected monitors, has passed validation.
Sections read_sections(const std::string& text) {
    if (text.size() > max_file) {
        fail("configuration exceeds 256 KiB");
    }
    // Allow international place names, but reject invalid UTF-8 and control bytes.
    if (!g_utf8_validate(text.data(), static_cast<gssize>(text.size()), nullptr)) {
        fail("Invalid UTF-8.");
    }
    std::size_t offset = text.compare(0, 3, "\xef\xbb\xbf") == 0 ? 3 : 0;
    for (std::size_t i = offset; i < text.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(text.at(i));
        if (c != '\n' && c != '\r' && c != '\t' && (c < 32 || c == 127)) {
            fail("control byte in configuration");
        }
    }
    std::map<std::string, Fields> sections;
    std::string section, line;
    std::istringstream in(text.substr(offset));
    std::size_t n = 0;
    while (std::getline(in, line)) {
        ++n;
        if (n > 8192 || line.size() > 1024) {
            fail("configuration line/count limit exceeded");
        }
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.find('\r') != line.npos) {
            fail("embedded carriage return");
        }
        line = trim(line);
        if (line.empty() || line.front() == ';' || line.front() == '#') {
            continue;
        }
        if (line.front() == '[') {
            if (line.back() != ']') {
                fail("malformed section on line " + std::to_string(n));
            }
            section = trim(line.substr(1, line.size() - 2));
            bool mon = section.rfind("monitor:", 0) == 0 && valid_name(section.substr(8));
            bool location = section.rfind("location:", 0) == 0;
            if (location) {
                auto id = integer(section.substr(9), 1, max_locations);
                if (section != "location:" + std::to_string(id)) {
                    fail("Use a canonical location number.");
                }
            }

            if (section != "redshade" && section != "manual" && section != "randr" && !mon &&
                !location) {
                fail("unknown section on line " + std::to_string(n));
            }
            if (sections.size() >= max_monitors + max_locations + 3 ||
                !sections.emplace(section, Fields {}).second) {
                fail("duplicate or excessive sections");
            }
            continue;
        }
        auto p = line.find('=');
        if (section.empty() || p == line.npos) {
            fail("expected key=value on line " + std::to_string(n));
        }
        auto k = trim(line.substr(0, p)), v = trim(line.substr(p + 1));
        if (!valid_name(k) || v.empty() || v.size() > 256) {
            fail("invalid key/value on line " + std::to_string(n));
        }
        auto& fields = sections.at(section);
        if (fields.size() >= 32 || !fields.emplace(k, std::make_pair(v, n)).second) {
            fail("duplicate or excessive keys on line " + std::to_string(n));
        }
    }
    if (!sections.count("redshade")) {
        fail("missing [redshade] section");
    }
    return sections;
}

std::vector<Location> read_locations(const Sections& sections) {
    std::vector<Location> result;
    std::set<std::string> names;
    // The numeric suffix is the display order. Iterating the section map directly
    // would put location 10 before location 2.
    for (int id = 1; id <= max_locations; ++id) {
        auto it = sections.find("location:" + std::to_string(id));
        if (it == sections.end()) {
            continue;
        }
        if (id != static_cast<int>(result.size()) + 1) {
            fail("Location numbers must start at 1 and have no gaps.");
        }
        const auto& fields = it->second;
        if (fields.size() != 4 || !fields.count("name") || !fields.count("zone") ||
            !fields.count("lat") || !fields.count("lon")) {
            fail("A location requires name, zone, lat and lon.");
        }
        const auto& name = fields.at("name").first;
        const auto& zone = fields.at("zone").first;
        if (name.size() > 128 || name.find('\t') != name.npos || !names.insert(name).second) {
            fail("Invalid or duplicate location name.");
        }
        if (!valid_zone(zone)) {
            fail("Invalid time zone for " + name);
        }
        result.push_back({ name, zone, num(fields.at("lat").first, -90, 90),
                           num(fields.at("lon").first, -180, 180) });
    }
    return result;
}

void check_location(const Settings& settings, const Config& config) {
    if (settings.location >= static_cast<int>(config.locations.size())) {
        fail("Selected location does not exist.");
    }
    if (settings.solar && settings.location < 0) {
        fail("Solar scheduling requires a selected location.");
    }
}
} // namespace

Config parse(const std::string& text) {
    const auto sections = read_sections(text);
    Config c;
    c.locations = read_locations(sections);
    Fields f = sections.at("redshade");
    auto take = [&](const std::string& k) {
        std::string v;
        auto it = f.find(k);
        if (it != f.end()) {
            v = it->second.first;
            f.erase(it);
        }
        return v;
    };
    const auto provider = take("location-provider");
    const auto method = take("adjustment-method");
    if (!provider.empty() && provider != "none" && provider != "manual") {
        fail("Unsupported location provider.");
    }
    if (!method.empty() && method != "randr" && method != "auto") {
        fail("Only XRandR is supported.");
    }
    c.automatic_method = method == "auto";
    if (f.count("start-at-login")) {
        c.start_at_login = flag(take("start-at-login"));
    }

    // Import the single manual location used by 0.3. Named locations are always
    // written by the editor on the next Apply, without a second metadata file.
    if (sections.count("manual")) {
        const auto& m = sections.at("manual");
        if (!c.locations.empty() || provider == "none" || m.size() != 2 || !m.count("lat") ||
            !m.count("lon")) {
            fail("Conflicting or incomplete [manual] section.");
        }
        c.locations.push_back({ "Manual", "system", num(m.at("lat").first, -90, 90),
                                num(m.at("lon").first, -180, 180) });
        c.defaults.location = 0;
        if (!f.count("schedule") && !f.count("dawn-time") && !f.count("dusk-time")) {
            c.defaults.solar = true;
        }
    } else if (provider == "manual") {
        fail("Manual provider requires [manual].");
    }
    if (sections.count("randr")) {
        for (const auto& [key, value] : sections.at("randr")) {
            if (key != "preserve") {
                fail("Only preserve is valid in [randr].");
            }
            c.defaults.preserve = flag(value.first);
        }
    }
    // Files from earlier editors used the presence of monitor sections as
    // their mode. Explicit Common mode can now keep all these sections.
    const bool has_mode = f.count("independent") != 0;
    if (has_mode) {
        c.independent = flag(take("independent"));
    }
    apply_fields(c.defaults, f);
    check_location(c.defaults, c);
    for (const auto& [key, fields] : sections) {
        if (key.rfind("monitor:", 0) != 0) {
            continue;
        }
        if (c.monitors.size() >= max_monitors) {
            fail("Too many monitors.");
        }
        Settings settings = c.defaults;
        try {
            apply_fields(settings, fields);
            check_location(settings, c);
        } catch (const std::exception& error) {
            fail(key + ": " + error.what());
        }
        c.monitors.emplace(key.substr(8), settings);
    }
    if (!has_mode) {
        c.independent = !c.monitors.empty();
    }
    return c;
}

// Read through one descriptor. Reject a racing in-place edit instead of using
// a mixture of two revisions. Renaming a complete file is safe for readers.
std::string read_config(const std::string& path) {
    struct FD {
        int fd;

        ~FD() {
            if (fd >= 0) {
                close(fd);
            }
        }
    } f { open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK) };

    if (f.fd < 0) {
        fail("cannot open configuration: " + std::string(strerror(errno)));
    }
    struct stat before {}, after {};
    if (fstat(f.fd, &before) < 0 || !S_ISREG(before.st_mode) || before.st_size < 0 ||
        static_cast<std::uintmax_t>(before.st_size) > max_file) {
        fail("configuration must be a bounded regular file");
    }
    if (before.st_uid != geteuid() || (before.st_mode & (S_IWGRP | S_IWOTH))) {
        fail("configuration must be owned by current user and not group/world writable");
    }
    std::string text;
    std::array<char, 4096> b {};
    for (;;) {
        ssize_t n = read(f.fd, b.data(), b.size());
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            fail("configuration read failed");
        }
        if (n == 0) {
            break;
        }
        auto count = static_cast<std::size_t>(n);
        if (count > b.size() || count > max_file - text.size()) {
            fail("configuration too large");
        }
        text.append(b.data(), count);
    }
    if (fstat(f.fd, &after) < 0 || before.st_size != after.st_size ||
        before.st_mtim.tv_sec != after.st_mtim.tv_sec ||
        before.st_mtim.tv_nsec != after.st_mtim.tv_nsec ||
        before.st_ctim.tv_sec != after.st_ctim.tv_sec ||
        before.st_ctim.tv_nsec != after.st_ctim.tv_nsec ||
        text.size() != static_cast<std::size_t>(before.st_size)) {
        fail("configuration changed during read; use atomic replacement");
    }
    return text;
}

Config load(const std::string& path) {
    return parse(read_config(path));
}

Color mix(const Color& a, const Color& b, double f) {
    f = std::clamp(f, 0., 1.);
    Color c;
    c.temp = a.temp + (b.temp - a.temp) * f;
    c.brightness = a.brightness + (b.brightness - a.brightness) * f;
    for (std::size_t i = 0; i < 3; ++i) {
        c.gamma.at(i) = a.gamma.at(i) + (b.gamma.at(i) - a.gamma.at(i)) * f;
    }
    return c;
}

namespace {
// GLib converts the instant in a specific IANA zone, including DST changes.
// Avoid process-wide TZ changes when two profiles use different clocks.
double local_minutes(std::time_t instant, const Location* location) {
    if (!location || location->zone == "system") {
        std::tm tm {};
        if (!localtime_r(&instant, &tm)) {
            fail("Local time unavailable.");
        }
        return tm.tm_hour * 60 + tm.tm_min + tm.tm_sec / 60.0;
    }
    using Zone = std::unique_ptr<GTimeZone, decltype(&g_time_zone_unref)>;
    using Date = std::unique_ptr<GDateTime, decltype(&g_date_time_unref)>;
    Zone zone(g_time_zone_new_identifier(location->zone.c_str()), g_time_zone_unref);
    Date utc(g_date_time_new_from_unix_utc(instant), g_date_time_unref);
    if (!zone || !utc) {
        fail("Zone or time unavailable.");
    }
    Date date(g_date_time_to_timezone(utc.get(), zone.get()), g_date_time_unref);
    if (!date) {
        fail("Time zone conversion failed.");
    }
    return g_date_time_get_hour(date.get()) * 60 + g_date_time_get_minute(date.get()) +
           g_date_time_get_second(date.get()) / 60.0;
}

// Map dawn, daytime, dusk and night to a continuous day fraction. The strict
// comparisons skip zero-duration ramps, so instantaneous switches are safe.
double fixed_fraction(const Settings& p, double minutes) {
    const double x = std::fmod(minutes - p.dawn_start + 1440.0, 1440.0);
    const auto offset = [&](int time) {
        return (time - p.dawn_start + 1440) % 1440;
    };
    const int morning = offset(p.dawn_end), evening = offset(p.dusk_start),
              night = offset(p.dusk_end);
    if (x < morning) {
        return x / morning;
    }
    if (x < evening) {
        return 1;
    }
    if (x < night) {
        return 1 - (x - evening) / (night - evening);
    }
    return 0;
}
} // namespace

Color target(const Settings& profile, const Config& config, std::time_t instant) {
    const Location* location =
        profile.location < 0 ? nullptr : &config.locations.at(profile.location);
    double fraction;
    if (profile.solar) {
        if (!location || profile.upper() <= profile.lower()) {
            fail("Invalid solar settings.");
        }
        const double angle = elevation(instant, location->lat, location->lon);
        fraction =
            std::clamp((angle - profile.lower()) / (profile.upper() - profile.lower()), 0., 1.);
    } else {
        fraction = fixed_fraction(profile, local_minutes(instant, location));
    }
    return mix(profile.night, profile.day, fraction);
}

Ramp linear(std::size_t n) {
    if (n < 2 || n > max_ramp) {
        fail("invalid ramp size");
    }
    Ramp r;
    for (auto& ch : r) {
        ch.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            ch.at(i) = static_cast<std::uint16_t>(
                std::lround(65535. * static_cast<double>(i) / static_cast<double>(n - 1)));
        }
    }
    return r;
}

// Start from the saved calibration or a synthetic linear ramp on every pass.
// Using the previous output as input would compound the correction.
Ramp transform(const Ramp& input, const Color& c, bool preserve) {
    validate_color(c);
    auto n = ramp_size(input);
    auto out = preserve ? input : linear(n);
    auto w = white(c.temp);
    for (std::size_t ch = 0; ch < 3; ++ch) {
        for (auto& v : out.at(ch)) {
            double x = std::pow((v / 65535.) * c.brightness * w.at(ch), 1. / c.gamma.at(ch));
            v = static_cast<std::uint16_t>(std::lround(std::clamp(x, 0., 1.) * 65535.));
        }
    }
    return out;
}

Ramp blend(const Ramp& a, const Ramp& b, double f) {
    auto n = ramp_size(a);
    if (ramp_size(b) != n || !std::isfinite(f)) {
        fail("invalid ramp blend");
    }
    f = std::clamp(f, 0., 1.);
    Ramp r = a;
    for (std::size_t c = 0; c < 3; ++c) {
        for (std::size_t i = 0; i < n; ++i) {
            r.at(c).at(i) = static_cast<std::uint16_t>(std::lround(
                a.at(c).at(i) + (static_cast<double>(b.at(c).at(i)) - a.at(c).at(i)) * f));
        }
    }
    return r;
}

// A cloned CRTC has one physical ramp. Editor-only flags such as linked
// sliders and the unused schedule should not cause a false conflict.
bool same(const Settings& a, const Settings& b) {
    auto color_equal = [](const Color& x, const Color& y) {
        return x.temp == y.temp && x.brightness == y.brightness && x.gamma == y.gamma;
    };
    if (!color_equal(a.day, b.day) || !color_equal(a.night, b.night) || a.enabled != b.enabled ||
        a.fade != b.fade || a.preserve != b.preserve || a.solar != b.solar ||
        a.location != b.location) {
        return false;
    }
    if (a.solar) {
        return a.upper() == b.upper() && a.lower() == b.lower();
    }
    return a.dawn_start == b.dawn_start && a.dawn_end == b.dawn_end &&
           a.dusk_start == b.dusk_start && a.dusk_end == b.dusk_end;
}
} // namespace rs
