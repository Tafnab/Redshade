// SPDX-License-Identifier: MIT
#pragma once

#include "model.hpp"
#include <cairo.h>
#include <optional>

namespace editor::atlas {

struct Point {
    double lat;
    double lon;
};

// The same projection is used for hit testing and for rendering. The map
// takes no network input and never queries the current user's location.
std::optional<Point> unproject(double x, double y, int width, int height);
void draw(cairo_t* canvas, int width, int height, std::optional<Point> marker);

class Places {
public:
    explicit Places(const string& city_file = "/usr/share/libtimezonemap/ui/cities15000.txt");
    std::optional<Location> representative(const string& zone) const;
    Location suggest(Point point) const;

private:
    struct Reference {
        Location location;
        string country;
        int band;
    };

    std::vector<Reference> references;
    std::vector<Location> cities;
};
} // namespace editor::atlas
