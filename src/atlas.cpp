// SPDX-License-Identifier: MIT
#include "atlas.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <glib.h>
#include <iterator>
#include <sstream>
#include <string_view>
#include <tuple>

namespace editor::atlas {
namespace {
struct Vertex {
    std::int16_t longitude, latitude;
};

struct Ring {
    int feature;
    const char* code;
    std::size_t first, count;
};

// Numeric map data is compiled in, so moving the executable cannot break
// the map. Country outlines and time bands are separate sets of polygons.
#include "../data/world.inc"

constexpr double pi = 3.14159265358979323846;

template <std::size_t N> constexpr bool fits(const Ring& ring, const Vertex (&)[N]) {
    return ring.count >= 3 && ring.first < N && ring.count <= N - ring.first;
}

constexpr bool valid_geometry() {
    for (const auto& ring : countries) {
        if (!fits(ring, countries_vertices)) {
            return false;
        }
    }
    for (const auto& ring : zones) {
        if (!fits(ring, zones_vertices)) {
            return false;
        }
    }
    return true;
}

static_assert(valid_geometry(), "A map outline goes beyond the vertex table");

// An eastward ray crosses a polygon an odd number of times from inside.
// Toggle across all rings of the same feature to account for holes.
template <std::size_t N, std::size_t M>
const Ring* region(Point point, const Ring (&rings)[N], const Vertex (&vertices)[M]) {
    const double x = point.lon * 100;
    const double y = point.lat * 100;
    const Ring* match = nullptr;
    for (const auto& ring : rings) {
        if (match && match->feature != ring.feature) {
            return match;
        }
        auto previous = vertices[ring.first + ring.count - 1];
        for (std::size_t i = 0; i < ring.count; ++i) {
            const auto current = vertices[ring.first + i];
            if ((current.latitude > y) != (previous.latitude > y)) {
                const double fraction =
                    (y - previous.latitude) / (current.latitude - previous.latitude);
                const double crossing =
                    previous.longitude + fraction * (current.longitude - previous.longitude);
                if (crossing > x) {
                    match = match ? nullptr : &ring;
                }
            }
            previous = current;
        }
    }
    return match;
}

template <std::size_t N>
void outline(cairo_t* canvas, const Ring& ring, const Vertex (&vertices)[N], int width,
             int height) {
    cairo_new_sub_path(canvas);
    for (std::size_t i = 0; i < ring.count; ++i) {
        const auto vertex = vertices[ring.first + i];
        cairo_line_to(canvas, width * ((vertex.longitude + 18000) / 36000.0),
                      height * ((9000 - vertex.latitude) / 18000.0));
    }
    cairo_close_path(canvas);
}

// tzdata uses signed degrees, minutes and optional seconds, with three
// degree digits for longitude and two for latitude.
std::optional<double> coordinate(std::string_view text, int degrees) {
    const auto start = static_cast<std::size_t>(degrees + 1);
    if ((text.size() != start + 2 && text.size() != start + 4) ||
        (text.front() != '+' && text.front() != '-') ||
        text.find_first_not_of("0123456789", 1) != text.npos) {
        return {};
    }
    auto number = [&](std::size_t pos, std::size_t length) {
        int value = 0;
        for (const auto digit : text.substr(pos, length)) {
            value = 10 * value + digit - '0';
        }
        return value;
    };
    int minutes = number(start, 2);
    int seconds = number(start + 2, 2);
    if (minutes >= 60 || seconds >= 60) {
        return {};
    }
    double value = number(1, degrees) + minutes / 60.0 + seconds / 3600.0;
    if (value > (degrees == 2 ? 90 : 180)) {
        return {};
    }
    return text.front() == '-' ? -value : value;
}

// Compare angular distances without taking the inverse sine. This also
// handles two cities that straddle the international date line.
double distance_score(Point point, const Location& city) {
    constexpr double radians = pi / 180;
    double dy = std::sin((point.lat - city.lat) * radians / 2);
    double dx = std::sin((point.lon - city.lon) * radians / 2);
    return dy * dy + std::cos(city.lat * radians) * std::cos(point.lat * radians) * dx * dx;
}

std::optional<Location> read_city(const string& line) {
    // Only the name, coordinates and time zone from a GeoNames record are needed.
    std::array<std::string_view, 19> columns;
    std::string_view remaining(line);
    for (auto& column : columns) {
        auto split = remaining.find('\t');
        if (split == remaining.npos && &column != &columns.back()) {
            return {};
        }
        column = remaining.substr(0, split);
        if (split != remaining.npos) {
            remaining.remove_prefix(split + 1);
        }
    }
    auto decimal = [](std::string_view field, double& value, int limit) {
        const char* end = field.data() + field.size();
        auto result = std::from_chars(field.data(), end, value);
        return result.ec == std::errc {} && result.ptr == end && std::isfinite(value) &&
               std::abs(value) <= limit;
    };
    Location city;
    city.name = columns.at(1);
    city.zone = columns.at(17);
    if (city.name.empty() || city.name.size() > 128 || city.zone.empty() ||
        city.zone.size() > 128 ||
        !g_utf8_validate(city.name.data(), static_cast<gssize>(city.name.size()), nullptr) ||
        !decimal(columns.at(4), city.lat, 90) || !decimal(columns.at(5), city.lon, 180)) {
        return {};
    }
    return city;
}
} // namespace

std::optional<Point> unproject(double x, double y, int width, int height) {
    if (width <= 0 || height <= 0 || !std::isfinite(x) || !std::isfinite(y) || x < 0 || x > width ||
        y < 0 || y > height) {
        return {};
    }
    return Point { 90 - y / height * 180, x / width * 360 - 180 };
}

void draw(cairo_t* canvas, int width, int height, std::optional<Point> marker) {
    if (width <= 0 || height <= 0) {
        return;
    }
    cairo_save(canvas);
    cairo_set_source_rgb(canvas, 0.81, 0.90, 0.95);
    cairo_paint(canvas);
    cairo_set_line_join(canvas, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_width(canvas, 0.6);
    for (const auto& country : countries) {
        outline(canvas, country, countries_vertices, width, height);
        cairo_set_source_rgb(canvas, 0.98, 0.97, 0.90);
        cairo_fill_preserve(canvas);
        cairo_set_source_rgba(canvas, 0.24, 0.35, 0.39, 0.66);
        cairo_stroke(canvas);
    }

    // Bands illustrate approximate boundaries. Time calculations always
    // use the selected IANA zone from the machine's current tzdata.
    auto* selected = marker ? region(*marker, zones, zones_vertices) : nullptr;
    cairo_set_fill_rule(canvas, CAIRO_FILL_RULE_EVEN_ODD);
    if (selected) {
        for (const auto& ring : zones) {
            if (ring.feature == selected->feature) {
                outline(canvas, ring, zones_vertices, width, height);
            }
        }
        cairo_set_source_rgba(canvas, 0.07, 0.57, 0.54, 0.33);
        cairo_fill(canvas);
    }
    for (const auto& ring : zones) {
        outline(canvas, ring, zones_vertices, width, height);
    }
    cairo_set_source_rgba(canvas, 0.10, 0.30, 0.47, 0.48);
    cairo_stroke(canvas);

    if (marker) {
        double x = width * ((marker->lon + 180) / 360);
        double y = height * ((90 - marker->lat) / 180);
        cairo_arc(canvas, x, y, 6, 0, 2 * pi);
        cairo_set_source_rgb(canvas, 0.76, 0.16, 0.09);
        cairo_fill_preserve(canvas);
        cairo_set_source_rgb(canvas, 1, 1, 1);
        cairo_set_line_width(canvas, 2);
        cairo_stroke(canvas);
    }
    cairo_restore(canvas);
}

Places::Places(const string& city_file) {
    std::ifstream table("/usr/share/zoneinfo/zone.tab");
    string line;
    while (std::getline(table, line) && references.size() < 2048) {
        if (line.empty() || line.front() == '#' || line.size() > 4096) {
            continue;
        }
        std::istringstream fields(line);
        string country, coords, zone;
        if (!(fields >> country >> coords >> zone) || !rs::valid_zone(zone)) {
            continue;
        }
        auto split = coords.find_first_of("+-", 1);
        if (split == string::npos) {
            continue;
        }
        auto lat = coordinate(coords.substr(0, split), 2);
        auto lon = coordinate(coords.substr(split), 3);
        if (!lat || !lon) {
            continue;
        }
        string name = zone.substr(zone.find_last_of('/') + 1);
        std::replace(name.begin(), name.end(), '_', ' ');
        const auto* band = region({ *lat, *lon }, zones, zones_vertices);
        references.push_back({ { name, zone, *lat, *lon }, country, band ? band->feature : -1 });
    }

    // Older installations often already have the optional GeoNames text file.
    // This reads geographic data only. No external map library is loaded.
    std::ifstream input(city_file);
    std::array<char, 32768> buffer {};
    while (cities.size() < 100000 && input.getline(buffer.data(), buffer.size())) {
        if (auto city = read_city(buffer.data())) {
            cities.push_back(std::move(*city));
        }
    }
}

std::optional<Location> Places::representative(const string& zone) const {
    for (const auto& item : references) {
        if (item.location.zone == zone) {
            return item.location;
        }
    }
    return {};
}

Location Places::suggest(Point point) const {
    Location result { "", "system", point.lat, point.lon };
    const auto* country = region(point, countries, countries_vertices);
    const auto* band = region(point, zones, zones_vertices);
    // This is the haversine of a central angle on a spherical Earth.
    auto radius_score = [](double kilometres) {
        constexpr double earth_radius_km = 6371;
        return std::pow(std::sin(kilometres / (2 * earth_radius_km)), 2);
    };

    // Compare criteria in order. A nearby IANA reference is more useful
    // than the first name of a broad band. Phoenix and Denver are a case
    // in point because their summer rules differ.
    const double nearby = radius_score(250);
    auto rank = [&](const Reference& place) {
        double distance = distance_score(point, place.location);
        bool different_country = country && place.country != country->code;
        bool different_band = band && place.band != band->feature;
        bool prefer_band_name =
            distance >= nearby && country && band && place.location.zone == band->code;
        return std::make_tuple(different_country, different_band, distance >= nearby,
                               !prefer_band_name, distance);
    };
    if (!references.empty()) {
        const auto choice = std::min_element(references.begin(), references.end(),
                                             [&](const Reference& a, const Reference& b) {
                                                 return rank(a) < rank(b);
                                             });
        result.zone = choice->location.zone;
        if (distance_score(point, choice->location) < nearby) {
            result.name = choice->location.name;
        }
    }

    // A city within about 150 km gives a more local suggestion. Keep the
    // actual clicked coordinates for solar scheduling, even near a city.
    const Location* nearest = nullptr;
    double best = radius_score(150);
    for (const auto& city : cities) {
        const auto score = distance_score(point, city);
        if (score < best) {
            best = score;
            nearest = &city;
        }
    }
    if (nearest && rs::valid_zone(nearest->zone)) {
        result.name = nearest->name;
        result.zone = nearest->zone;
    }
    return result;
}
} // namespace editor::atlas
