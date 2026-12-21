// SPDX-License-Identifier: MIT
// Model tests use no display server and never spawn or contact a daemon.
#include "atlas.hpp"
#include "model.hpp"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using namespace editor;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

template <class Task> void expect_error(Task task) {
    bool rejected = false;
    try {
        task();
    } catch (const std::exception&) {
        rejected = true;
    }
    assert(rejected);
}

struct TemporaryHome {
    fs::path directory;

    TemporaryHome() {
        // Set HOME only inside this test process. The real editor has one path.
        string pattern = (fs::temp_directory_path() / "redshade-check-XXXXXX").string();
        if (!mkdtemp(pattern.data())) {
            throw std::runtime_error("Cannot allocate temporary home");
        }
        directory = pattern;
        if (setenv("HOME", directory.c_str(), 1) != 0) {
            throw std::runtime_error("Cannot set HOME");
        }
    }

    ~TemporaryHome() {
        std::error_code ignored;
        fs::remove_all(directory, ignored);
    }
};

void test_document(const TemporaryHome& home) {
    Document document;
    assert(document.path == home.directory / ".config" / "redshade" / "redshade.conf");
    auto draft = document.open();
    assert(!fs::exists(document.path.parent_path()));
    assert(!draft.defaults.solar && draft.defaults.location == -1 && draft.locations.empty());
    assert(draft.start_at_login && draft.defaults.fade && draft.monitors.empty());
    draft.start_at_login = false;
    draft.defaults.day.temp = 6400;
    document.save(draft);
    auto file = rs::read_config(document.path);
    assert(file.find("[monitor:") == string::npos);
    assert(file.find("[redshade]") != string::npos);
    struct stat info {};
    assert(stat(document.path.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
    auto reopened = document.open();
    assert(reopened.defaults.day.temp == 6400 && !reopened.start_at_login);
    prepare_outputs(draft, { { "DP-1", 10 }, { "HDMI-1", 20 } });
    draft.monitors.at("DP-1").night.temp = 3100;
    draft.monitors.at("HDMI-1").night.temp = 4200;
    draft.monitors.at("HDMI-1").enabled = false;
    document.save(draft);
    file = rs::read_config(document.path);
    assert(file.find("[monitor:HDMI-1]") != string::npos &&
           file.find("[monitor:DP-1]") != string::npos);
    // Reopening after hot-unplug retains the disconnected output.
    reopened = document.open();
    prepare_outputs(reopened, { { "DP-1", 10 } });
    assert(reopened.monitors.size() == 2);
    assert(reopened.for_output("HDMI-1").night.temp == 4200);
    assert(!reopened.for_output("HDMI-1").enabled);
    assert(reopened.for_output("DP-1").night.temp == 3100);
    expect_error([&] {
        prepare_outputs(reopened, { { "DP-1", 10 }, { "HDMI-1", 10 } });
    });
    draft.monitors.at("DP-1").day.temp = 999;
    expect_error([&] {
        document.save(draft);
    });
    assert(rs::read_config(document.path) == file);
    reopened.independent = false;
    reopened.defaults.night.temp = 3700;
    document.save(reopened);
    reopened = document.open();
    assert(!reopened.independent && reopened.monitors.size() == 2);
    assert(reopened.for_output("HDMI-1").enabled && reopened.for_output("DP-1").night.temp == 3700);
    prepare_outputs(reopened, { { "DP-1", 10 }, { "DP-2", 11 } });
    assert(reopened.for_output("DP-1").night.temp == 3100);
    assert(reopened.for_output("DP-2").night.temp == 3700);
    assert(!reopened.for_output("HDMI-1").enabled);
    assert(rs::read_config(document.path).find("[monitor:HDMI-1]") != string::npos);
    assert(std::distance(fs::directory_iterator(document.path.parent_path()),
                         fs::directory_iterator {}) == 1);
    // External edits and malformed files must not be lost on Apply.
    std::ofstream(document.path) << "[redshade]\ntemp-night=4000\n";
    expect_error([&] {
        document.save(reopened);
    });
    assert(document.open().defaults.night.temp == 4000);
    std::ofstream(document.path) << "[redshade]\nhook=/bad\n";
    Document invalid;
    expect_error([&] {
        invalid.open();
    });
    expect_error([&] {
        invalid.save(reopened);
    });
    assert(rs::read_config(document.path).find("hook=") != string::npos);
    auto original = document.path.parent_path() / "other";
    fs::rename(document.path, original);
    fs::create_symlink(original, document.path);
    expect_error([&] {
        document.open();
    });
    expect_error([&] {
        document.save(reopened);
    });
}

void test_locations() {
    Config c;
    c.independent = true;
    c.locations = { { "Miami", "America/New_York", 29.2, -82.6 },
                    { "Reykjavík", "Atlantic/Reykjavik", 64.1, -21.9 },
                    { "Sydney", "Australia/Sydney", -33.87, 151.21 } };
    c.defaults.location = 1;
    c.monitors["DP-1"].location = 0;
    c.monitors["DP-1"].solar = true;
    c.monitors["HDMI-1"].location = 2;
    auto before = encode(c);
    move_location(c, 0, -1);
    move_location(c, 2, 1);
    assert(encode(c) == before);
    move_location(c, 0, 1);
    Config restored = rs::parse(encode(c));
    assert(restored.locations.front().name == "Reykjavík");
    assert(restored.defaults.location == 0);
    assert(restored.for_output("DP-1").location == 1);
    assert(restored.for_output("HDMI-1").location == 2);
    move_location(restored, 1, -1);
    assert(encode(restored) == before);
    c = restored; // Return to the original order before checking time zones.
    remove_location(restored, 0);
    assert(!restored.for_output("DP-1").solar && restored.for_output("DP-1").location == -1);
    assert(restored.defaults.location == 0 && restored.for_output("HDMI-1").location == 1);
    remove_location(restored, 1);
    remove_location(restored, 0);
    assert(restored.locations.empty() && restored.defaults.location == -1);
    assert(rs::parse(encode(restored)).locations.empty());
    // Use a winter date when 09:00 UTC is 04:00 in New York.
    c.defaults.location = 0;
    c.defaults.solar = false;
    assert(rs::target(c.defaults, c, 9 * 3600).temp == 4500);
    c.defaults.location = 1;
    assert(rs::target(c.defaults, c, 9 * 3600).temp == 6500);
    c.defaults.dawn_end = 1300;
    expect_error([&] {
        rs::parse(encode(c));
    });
    c.defaults.solar = true;
    assert(rs::parse(encode(c)).defaults.solar);
    c.defaults.location = -1;
    expect_error([&] {
        rs::parse(encode(c));
    });
    c.defaults.solar = false;
    c.defaults.dawn_end = 420;
    c.locations.front().name = "Injected\n[monitor:X]";
    expect_error([&] {
        encode(c);
    });
    expect_error([] {
        rs::parse("[redshade]\nlocation=1\n");
    });
    expect_error([] {
        rs::parse("[redshade]\n[location:2]\nname=A\nzone=UTC\nlat=1\nlon=0\n");
    });
    expect_error([] {
        rs::parse("[redshade]\n[location:1]\nname=A\nzone=../UTC\nlat=1\nlon=0\n");
    });
    auto legacy =
        rs::parse("[redshade]\nlocation-provider=manual\n[manual]\nlat=27.2\nlon=-80.2\n");
    assert(legacy.defaults.solar && legacy.locations.size() == 1);
    assert(rs::parse(encode(legacy)).defaults.location == 0);
}

void test_atlas(const TemporaryHome& home) {
    using atlas::Point;
    assert(!atlas::unproject(-1, 0, 400, 200));
    assert(!atlas::unproject(0, 0, 0, 200));
    assert(!atlas::unproject(401, 5, 400, 200));
    auto middle = atlas::unproject(200, 100, 400, 200);
    assert(middle && middle->lat == 0 && middle->lon == 0);
    auto corner = atlas::unproject(840, 360, 840, 360);
    assert(corner && corner->lat == -90 && corner->lon == 180);

    // Make sure the editor works without the optional city list, including
    // where areas in the same time band follow different daylight rules.
    atlas::Places bare("");
    assert(bare.suggest({ 27.2, -80.2 }).zone == "America/New_York");
    assert(bare.suggest({ 33.45, -112.07 }).zone == "America/Phoenix");
    assert(bare.suggest({ 39.74, -104.99 }).zone == "America/Denver");
    assert(bare.suggest({ 51.50, -0.13 }).zone == "Europe/London");
    assert(bare.suggest({ 35.68, 139.65 }).zone == "Asia/Tokyo");
    assert(bare.suggest({ -33.87, 151.2 }).zone == "Australia/Sydney");
    auto city = bare.representative("America/New_York");
    assert(city && city->lat > 40.70 && city->lat < 40.73 && city->lon < -74.0);
    assert(!bare.representative("Not/A_Zone"));

    // The returned pin stays at the point clicked, even when we find a
    // nearby named place. Bad rows in a data file are ignored.
    auto sample = home.directory / "cities.txt";
    {
        std::ofstream out(sample);
        out << "incomplete\trow\n";
        for (auto lat : { "nan", "-200", "27.197" }) {
            out << "1\tSample town\t\t\t" << lat
                << "\t-80.25\tP\tPPL\tUS\t\t\t\t\t\t10000\t\t0\tAmerica/New_York\t2026-01-01\n";
        }
    }
    atlas::Places with_cities(sample.string());
    const auto point = with_cities.suggest({ 27.2, -80.2 });
    assert(point.name == "Sample town" && point.zone == "America/New_York");
    assert(point.lat == 27.2 && point.lon == -80.2);

    // Exercise Cairo directly so CI needs no display server or desktop session.
    auto* surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 840, 360);
    auto* painter = cairo_create(surface);
    atlas::draw(painter, 840, 360, {});
    atlas::draw(painter, 840, 360, Point { 27.2, -80.2 });
    assert(cairo_status(painter) == CAIRO_STATUS_SUCCESS);
    cairo_destroy(painter);
    cairo_surface_destroy(surface);
}

void test_suspend() {
    const auto start = Control::Time {};
    Control offline([](const string&) -> string {
        throw rs::Offline();
    });
    for (int minutes : { 30, 60, 120 }) {
        offline.act("suspend", minutes, start);
        assert(offline.suspended() && offline.remaining(start) == minutes * 60);
        offline.sync(start + std::chrono::minutes(minutes));
        assert(!offline.suspended());
    }
    offline.act("suspend", 30, start);
    offline.act("enable", 30, start + 5min);
    assert(!offline.suspended());
    expect_error([&] {
        offline.act("suspend", 0, start);
    });
    // Replay the protocol in memory. Neither a real socket nor a running
    // controller is needed for state recovery, early resume and error cases.
    std::vector<string> commands;
    Control client([&](const string& command) -> string {
        commands.push_back(command);
        if (command == "state") {
            return "OK\t0\t900\n";
        }
        if (command == "suspend 120") {
            return "ERR\tRefused\n";
        }
        return "OK\tAccepted\n";
    });
    client.sync(start);
    assert(client.online() && client.suspended() && client.remaining(start) == 900);
    client.act("enable", 30, start);
    assert(!client.suspended() && commands.back() == "enable");
    client.act("suspend", 60, start);
    assert(client.suspended() && commands.back() == "suspend 60");
    client.act("disable", 60, start);
    assert(!client.suspended());
    expect_error([&] {
        client.act("suspend", 120, start);
    });
    assert(!client.suspended());
    Control malformed([](const string&) -> string {
        return "OK\t0\t7201\n";
    });
    expect_error([&] {
        malformed.sync(start);
    });
}
} // namespace

int main() {
    TemporaryHome home;
    test_document(home);
    test_locations();
    test_suspend();
    test_atlas(home);
    std::cout << "Passed: single-file saves, conflicts, validation, monitor profiles, locations, "
                 "zones, suspend controls and offline map.\n";
}
