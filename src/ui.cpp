// SPDX-License-Identifier: MIT
#include "outputs.hpp"
#include "security.hpp"
#include "session.hpp"
#include "widgets.hpp"
#include <algorithm>
#include <charconv>
#include <functional>
#include <gtkmm/plug.h>
#include <iostream>
#include <memory>
#include <stdexcept>

#include "tray-events.hpp"

namespace editor {
namespace {
// Keep hour and minute editing independent, but only pass a bounded
// minute-of-day value between a time field and the configuration model.
class TimeBox : public Gtk::Box {
    Gtk::SpinButton hours, minutes;

    void add_part(Gtk::SpinButton& part, int limit) {
        spin(part, 0, limit, 1, 0, 2);
        part.signal_output().connect(
            [&part] {
                auto digits = std::to_string(part.get_value_as_int());
                part.set_text(digits.size() == 1 ? "0" + digits : digits);
                return true;
            },
            false);
        pack_start(part, Gtk::PACK_SHRINK);
    }

public:
    TimeBox() : Gtk::Box(Gtk::ORIENTATION_HORIZONTAL, 3) {
        add_part(hours, 23);
        pack_start(*Gtk::make_managed<Gtk::Label>(":"), Gtk::PACK_SHRINK);
        add_part(minutes, 59);
    }

    void set(int minute_of_day) {
        hours.set_value(minute_of_day / 60);
        minutes.set_value(minute_of_day % 60);
    }

    int value() const {
        return 60 * hours.get_value_as_int() + minutes.get_value_as_int();
    }

    int get() {
        hours.update();
        minutes.update();
        return value();
    }

    void watch(const sigc::slot<void>& action) {
        hours.signal_value_changed().connect(action);
        minutes.signal_value_changed().connect(action);
    }
};

// Ellipsize long names in the closed field to leave room for the buttons.
void limit_choice(Gtk::ComboBoxText& combo, int characters) {
    for (auto* cell : combo.get_cells()) {
        if (auto* renderer = dynamic_cast<Gtk::CellRendererText*>(cell)) {
            renderer->property_max_width_chars() = characters;
            renderer->property_ellipsize() = Pango::ELLIPSIZE_END;
        }
    }
}

// The form edits one profile at a time. Capture it before changing the
// selection. The empty connector name denotes the default profile.
class Panel : public Gtk::Box {
    Document document;
    Config draft;
    string saved_text;
    string key;
    bool loading = false;
    Identifiers identifiers;
    std::vector<Output> outputs;
    Control control;
    sigc::connection expiry, preview_tick, display_changed;
    Gtk::Button preview_day { "Preview Day" }, preview_night { "Preview Night" };
    string preview_token;
    bool night_active = false;
    Control::Time preview_until;

    Gtk::ComboBoxText monitor, locations, method, duration;
    Gtk::CheckButton independent { "Independent settings" }, link { "Link RGB gamma" },
        custom { "Custom elevations" }, fade { "Fade" }, autologin { "Start at login" };
    Gtk::RadioButton solar { "Solar elevation" }, fixed { "Fixed times" };
    Gtk::SpinButton day, night, day_brightness, night_brightness, high, low;
    std::array<Gtk::SpinButton, 3> day_gamma, night_gamma;
    std::array<TimeBox, 4> times;
    Gtk::Label status, validation;
    Gtk::Button pause { "Suspend" };

    Gtk::Window& parent() {
        return dynamic_cast<Gtk::Window&>(*get_toplevel());
    }

    // Never let a file or controller exception escape into GTK's event loop.
    void safe(const std::function<void()>& operation) {
        try {
            operation();
        } catch (const std::exception& problem) {
            msg(parent(), problem.what());
        }
    }

    Gtk::Button& button(Gtk::Box& container, const string& caption, std::function<void()> action) {
        auto& control_button = *Gtk::make_managed<Gtk::Button>(caption);
        container.pack_start(control_button, Gtk::PACK_SHRINK);
        control_button.signal_clicked().connect([this, action = std::move(action)] {
            safe(action);
        });
        return control_button;
    }

    Gtk::Box& row() {
        auto& line = *Gtk::make_managed<Gtk::Box>(Gtk::ORIENTATION_HORIZONTAL, 6);
        pack_start(line, Gtk::PACK_SHRINK);
        return line;
    }

    void separator() {
        auto* rule = Gtk::make_managed<Gtk::Separator>();
        pack_start(*rule, Gtk::PACK_SHRINK);
    }

    void divider(Gtk::Box& box) {
        auto* line = Gtk::manage(new Gtk::Separator(Gtk::ORIENTATION_VERTICAL));
        line->get_style_context()->add_class("button-divider");
        box.pack_start(*line, Gtk::PACK_SHRINK);
    }

    Settings& profile() {
        return key.empty() ? draft.defaults : draft.monitors.at(key);
    }

    // This is the only path from widgets into a profile. A refresh emits
    // GTK changed signals too, so suppress capture while filling the form.
    void capture() {
        if (loading) {
            return;
        }
        auto& p = profile();
        for (auto* widget : { &day, &night, &day_brightness, &night_brightness, &high, &low }) {
            widget->update();
        }
        p.day.temp = day.get_value_as_int();
        p.night.temp = night.get_value_as_int();
        p.day.brightness = day_brightness.get_value();
        p.night.brightness = night_brightness.get_value();
        p.high = high.get_value();
        p.low = low.get_value();
        p.link = link.get_active();
        for (std::size_t i = 0; i < day_gamma.size(); ++i) {
            day_gamma.at(i).update();
            night_gamma.at(i).update();
            p.day.gamma.at(i) = day_gamma.at(p.link ? 0 : i).get_value();
            p.night.gamma.at(i) = night_gamma.at(p.link ? 0 : i).get_value();
        }
        p.solar = solar.get_active();
        p.custom = custom.get_active();
        p.fade = fade.get_active();
        p.dawn_start = times.at(0).get();
        p.dawn_end = times.at(1).get();
        p.dusk_start = times.at(2).get();
        p.dusk_end = times.at(3).get();
        select_location(p, std::max(-1, locations.get_active_row_number() - 1));
        draft.start_at_login = autologin.get_active();
        draft.automatic_method = method.get_active_row_number() == 0;
    }

    bool attached(const string& name) const {
        return std::any_of(outputs.begin(), outputs.end(), [&](const Output& output) {
            return output.name == name;
        });
    }

    // The document retains all connectors. Populate the chooser only from
    // live XRandR outputs. New profiles copy the current, possibly unsaved,
    // Common settings exactly once.
    void list_outputs() {
        loading = true;
        monitor.remove_all();
        monitor.append("*", "Common");
        monitor.set_sensitive(draft.independent && !outputs.empty());
        if (draft.independent) {
            for (const auto& output : outputs) {
                draft.monitors.try_emplace(output.name, draft.defaults);
                monitor.append(output.name, output.name);
            }
        }
        if (key.empty() || !draft.independent || !attached(key) || !monitor.set_active_id(key)) {
            key.clear();
            monitor.set_active(0);
        }
        preview_day.set_sensitive(!outputs.empty());
        preview_night.set_sensitive(!outputs.empty());
        loading = false;
    }

    void refresh_outputs() {
        auto current = monitors();
        if (current.size() == outputs.size() &&
            std::equal(current.begin(), current.end(), outputs.begin(),
                       [](const Output& a, const Output& b) {
                           return a.name == b.name && a.crtc == b.crtc;
                       })) {
            return;
        }
        capture();
        outputs = std::move(current);
        list_outputs();
        show_profile();
        cancel_preview();
    }

    void show_profile() {
        loading = true;
        const auto& p = profile();
        day.set_value(p.day.temp);
        night.set_value(p.night.temp);
        day_brightness.set_value(p.day.brightness);
        night_brightness.set_value(p.night.brightness);
        for (std::size_t i = 0; i < day_gamma.size(); ++i) {
            day_gamma.at(i).set_value(p.day.gamma.at(i));
            night_gamma.at(i).set_value(p.night.gamma.at(i));
        }
        link.set_active(p.link);
        fixed.set_active(!p.solar);
        solar.set_active(p.solar);
        custom.set_active(p.custom);
        fade.set_active(p.fade);
        high.set_value(p.high);
        low.set_value(p.low);
        times.at(0).set(p.dawn_start);
        times.at(1).set(p.dawn_end);
        times.at(2).set(p.dusk_start);
        times.at(3).set(p.dusk_end);
        locations.remove_all();
        locations.append("None");
        for (const auto& place : draft.locations) {
            locations.append(place.name + " — " +
                             (place.zone == "system" ? "System time zone" : place.zone));
        }
        locations.set_active(p.location + 1);
        autologin.set_active(draft.start_at_login);
        method.set_active(draft.automatic_method ? 0 : 1);
        loading = false;
        refresh();
    }

    void refresh() {
        if (loading) {
            return;
        }
        loading = true;
        const bool has_location = locations.get_active_row_number() > 0;
        solar.set_sensitive(has_location);
        if (!has_location && solar.get_active()) {
            fixed.set_active(true);
        }
        const bool use_sun = solar.get_active();
        const bool own_thresholds = use_sun && custom.get_active();
        custom.set_sensitive(use_sun);
        high.set_sensitive(own_thresholds);
        low.set_sensitive(own_thresholds);
        for (auto& time : times) {
            time.set_sensitive(!use_sun);
        }
        for (std::size_t i = 1; i < day_gamma.size(); ++i) {
            day_gamma.at(i).set_sensitive(!link.get_active());
            night_gamma.at(i).set_sensitive(!link.get_active());
            if (link.get_active()) {
                day_gamma.at(i).set_value(day_gamma.front().get_value());
                night_gamma.at(i).set_value(night_gamma.front().get_value());
            }
        }
        // Validate only the active schedule. Do not commit spin-button text
        // during typing, otherwise editing a two-digit time resets the cursor.
        auto minutes = [this](std::size_t index) {
            return times.at(index).value();
        };
        Settings test;
        test.dawn_start = minutes(0);
        test.dawn_end = minutes(1);
        test.dusk_start = minutes(2);
        test.dusk_end = minutes(3);
        string error;
        if (!use_sun && !rs::valid_intervals(test)) {
            error = "Dawn and dusk intervals must be ordered and cannot overlap.";
        }
        if (own_thresholds && low.get_value() >= high.get_value()) {
            error = "High elevation must exceed low elevation.";
        }
        if (error.empty()) {
            validation.set_text("");
        } else {
            validation.set_markup(error_markup(error));
        }
        validation.set_visible(!error.empty());
        loading = false;
    }

    void reload() {
        cancel_preview();
        auto fresh = document.open();
        draft = std::move(fresh);
        saved_text = encode(draft);
        key.clear();
        loading = true;
        independent.set_active(draft.independent);
        loading = false;
        list_outputs();
        show_profile();
        status.set_text("Settings file  •  ~/.config/redshade/redshade.conf");
        status.set_tooltip_text(document.path.string());
    }

    void apply_changes() {
        capture();
        outputs = monitors();
        cancel_preview();
        auto candidate = draft;
        if (candidate.independent) {
            prepare_outputs(candidate, outputs);
        }
        document.save(candidate);
        draft = std::move(candidate);
        saved_text = encode(draft);
        list_outputs();
        show_profile();
        status.set_text("Saved ~/.config/redshade/redshade.conf");
        // The file is committed at this point. Report login and controller
        // errors separately, so a failure in one cannot suppress the other.
        string problem;
        try {
            set_autostart(draft.start_at_login);
        } catch (const std::exception& e) {
            problem = "Login settings: " + string(e.what());
        }
        try {
            rs::command("reload");
            rs::notify_tray();
            status.set_text("Settings saved and reloaded by redshaded.");
        } catch (const rs::Offline&) {
            status.set_text("Settings saved. Controller stopped.");
        } catch (const std::exception& e) {
            problem += " Reload failed: " + string(e.what());
        }
        if (!problem.empty()) {
            throw std::runtime_error("Settings saved. " + problem);
        }
    }

public:
    // Reconcile on focus and XRandR events, never by idle polling.
    void reconcile_suspension() {
        try {
            refresh_outputs();
            bool was_suspended = control.suspended();
            control.sync(Control::Clock::now());
            show_suspension();
            if (was_suspended && !control.suspended()) {
                status.set_text("Suspension ended.");
            }
            if (!preview_token.empty() && (!control.online() || control.suspended())) {
                cancel_preview();
            }
        } catch (const std::exception& error) {
            status.set_markup(error_markup(error.what()));
        }
    }

private:
    // One expiry callback is enough. No background status polling is needed.
    void show_suspension() {
        expiry.disconnect();
        bool suspended = control.suspended();
        pause.set_label(suspended ? "Reactivate" : "Suspend");
        duration.set_sensitive(!suspended);
        auto style = pause.get_style_context();
        if (!suspended) {
            style->remove_class("reactivate");
            pause.set_tooltip_text("Temporarily suspend adjustment for the selected duration");
            return;
        }
        style->add_class("reactivate");
        pause.set_tooltip_text("Cancel suspension now. Enable has the same effect.");
        int seconds = std::max(1, control.remaining(Control::Clock::now()));
        expiry = Glib::signal_timeout().connect(
            [this] {
                safe([this] {
                    control.sync(Control::Clock::now());
                    show_suspension();
                    if (!control.suspended()) {
                        status.set_text("Suspension ended.");
                    }
                });
                return false;
            },
            static_cast<unsigned>(seconds) * 1000);
    }

    void runtime(const string& verb) {
        cancel_preview();
        if (verb == "enable" && control.suspended() && !control.online()) {
            // Cancelling a local countdown must not start a display controller.
            control.act("enable", 30, Control::Clock::now());
            show_suspension();
            status.set_text("Local timer cancelled.");
            return;
        }
        if (verb == "start" || verb == "enable") {
            rs::start_daemon();
            if (verb == "start") {
                if (!rs::notify_tray()) {
                    rs::launch("redshade-gtk");
                }
                control.sync(Control::Clock::now());
                show_suspension();
                status.set_text("Controller running. Apply to send your edited settings.");
                return;
            }
        }
        auto minutes = rs::duration_minutes(duration.get_active_id().raw());
        string message = control.act(verb, minutes, Control::Clock::now());
        show_suspension();
        status.set_text(message);
        rs::notify_tray();
    }

    void update_preview_labels() {
        preview_day.set_label("Preview Day");
        preview_night.set_label("Preview Night");
        if (preview_token.empty()) {
            return;
        }
        auto seconds =
            std::chrono::ceil<std::chrono::seconds>(preview_until - Control::Clock::now());
        auto& active = night_active ? preview_night : preview_day;
        active.set_label("End Preview (" + std::to_string(std::max<long>(seconds.count(), 0)) +
                         ")");
    }

    void cancel_preview() {
        if (preview_token.empty()) {
            return;
        }
        preview_tick.disconnect();
        auto token = std::move(preview_token);
        preview_token.clear();
        update_preview_labels();
        try {
            rs::command("end-preview " + token);
            status.set_text("Preview ended.");
        } catch (const rs::Offline&) {
            status.set_text("Controller stopped.");
        }
    }

    void preview_profile(bool use_night) {
        if (!preview_token.empty() && use_night == night_active) {
            cancel_preview();
            return;
        }
        auto selected = key;
        refresh_outputs();
        if (selected != key || outputs.empty()) {
            throw std::runtime_error("The selected output is no longer active.");
        }
        capture();
        if (!rs::running()) {
            throw std::runtime_error("Start Controller before previewing.");
        }
        auto* uuid = g_uuid_string_random();
        string token(uuid);
        g_free(uuid);
        rs::command(preview_command(profile(), use_night, key, token));
        preview_tick.disconnect();
        preview_token = token;
        night_active = use_night;
        preview_until = Control::Clock::now() + std::chrono::seconds(15);
        status.set_text(string(use_night ? "Night preview on " : "Day preview on ") +
                        (key.empty() ? "all attached monitors" : key));
        update_preview_labels();
        // Only the local label changes on a tick. No IPC until cancellation.
        preview_tick = Glib::signal_timeout().connect(
            [this, token] {
                if (preview_token != token) {
                    return false;
                }
                if (Control::Clock::now() >= preview_until) {
                    safe([this] {
                        cancel_preview();
                    });
                    return false;
                }
                update_preview_labels();
                return true;
            },
            250);
    }

    void build_header() {
        auto& top = row();
        top.pack_start(label("Monitor"), Gtk::PACK_SHRINK);
        limit_choice(monitor, 20);
        top.pack_start(monitor, Gtk::PACK_SHRINK);
        top.pack_start(independent, Gtk::PACK_SHRINK);
        button(top, "Identify", [this] {
            capture();
            outputs = monitors();
            list_outputs();
            show_profile();
            identifiers.show();
        });
        // Pack from the far edge so Help stays at the upper right on resize.
        auto* help_button = Gtk::manage(new Gtk::Button("Help"));
        top.pack_end(*help_button, Gtk::PACK_SHRINK);
        help_button->signal_clicked().connect([this] {
            safe([this] {
                help(parent());
            });
        });
        separator();
    }

    Gtk::Grid& grid() {
        auto& layout = *Gtk::make_managed<Gtk::Grid>();
        layout.set_column_spacing(6);
        layout.set_row_spacing(4);
        pack_start(layout, Gtk::PACK_SHRINK);
        return layout;
    }

    void build_color_grid() {
        auto& colors = grid();
        colors.attach(label("Display adjustment", true), 0, 0);
        colors.attach(label("Color temperature (K)"), 0, 1);
        colors.attach(label("Brightness"), 0, 2);
        colors.attach(label("Gamma (R / G / B)"), 0, 3);

        // The two columns use identical ranges and increments.
        auto period = [&](int column, const string& heading, Gtk::SpinButton& temperature,
                          Gtk::SpinButton& brightness, auto& gamma) {
            colors.attach(label(heading, true), column, 0);
            spin(temperature, 1000, 25000, 100, 0, 7);
            spin(brightness, 0.1, 1, 0.05, 2, 7);
            colors.attach(temperature, column, 1);
            colors.attach(brightness, column, 2);
            auto& rgb = *Gtk::make_managed<Gtk::Box>(Gtk::ORIENTATION_HORIZONTAL, 3);
            colors.attach(rgb, column, 3);
            for (auto& channel : gamma) {
                spin(channel, 0.1, 10, 0.05, 2, 4);
                rgb.pack_start(channel, Gtk::PACK_SHRINK);
            }
        };
        period(1, "Day", day, day_brightness, day_gamma);
        period(2, "Night", night, night_brightness, night_gamma);
        colors.attach(link, 1, 4, 2);
        separator();
    }

    void build_schedule() {
        pack_start(label("Day/night scheduling", true), Gtk::PACK_SHRINK);
        fixed.join_group(solar);
        auto& sun_options = row();
        sun_options.pack_start(solar, Gtk::PACK_SHRINK);
        sun_options.pack_start(custom, Gtk::PACK_SHRINK);
        auto threshold = [&](const string& caption, Gtk::SpinButton& degrees) {
            spin(degrees, -90, 90, 0.5, 1, 5);
            sun_options.pack_start(label(caption), Gtk::PACK_SHRINK);
            sun_options.pack_start(degrees, Gtk::PACK_SHRINK);
        };
        threshold("High", high);
        threshold("Low", low);
        solar.set_tooltip_text("Select a location to use solar elevation.");

        auto& clock = grid();
        clock.attach(fixed, 0, 0);
        auto interval = [&](int line, const string& title, TimeBox& start, TimeBox& end) {
            clock.attach(label(title), 1, line);
            clock.attach(start, 2, line);
            clock.attach(label("–"), 3, line);
            clock.attach(end, 4, line);
        };
        interval(0, "Dawn", times.at(0), times.at(1));
        interval(1, "Dusk", times.at(2), times.at(3));
        clock.attach(fade, 0, 2, 2);
        fade.set_tooltip_text("Fade changes when enabling or disabling adjustment.");

        auto& location_row = row();
        location_row.pack_start(label("Location / time zone"), Gtk::PACK_SHRINK);
        limit_choice(locations, 42);
        location_row.pack_start(locations, Gtk::PACK_EXPAND_WIDGET);
        button(location_row, "Manage…", [this] {
            capture();
            if (manage_locations(parent(), draft, profile().location)) {
                list_outputs();
                show_profile();
            }
        });
        separator();
    }

    void build_controller() {
        auto& options = row();
        options.pack_start(label("Adjustment method"), Gtk::PACK_SHRINK);
        method.append("Automatic");
        method.append("XRandR");
        options.pack_start(method, Gtk::PACK_EXPAND_WIDGET);
        autologin.set_tooltip_text(
            "Apply creates or removes your Redshade login entry for the controller and tray.");
        options.pack_start(autologin, Gtk::PACK_SHRINK);
        button(options, "Advanced…", [this] {
            capture();
            auto selected = key;
            auto edited = profile();
            advanced(parent(), edited);
            if (selected == key && (key.empty() || attached(key))) {
                profile() = edited;
            }
        });

        auto& actions = row();
        button(actions, "Start Controller", [this] {
            runtime("start");
        });
        button(actions, "Enable", [this] {
            runtime("enable");
        });
        button(actions, "Disable", [this] {
            runtime("disable");
        });
        button(actions, "Stop Controller", [this] {
            runtime("stop");
        });
        status.set_halign(Gtk::ALIGN_START);
        status.set_line_wrap(true);
        status.set_max_width_chars(78);
        pack_start(status, Gtk::PACK_SHRINK);
        validation.set_halign(Gtk::ALIGN_START);
        validation.set_line_wrap(true);
        validation.set_no_show_all(true);
        pack_start(validation, Gtk::PACK_SHRINK);
        separator();
    }

    void build_footer() {
        auto& footer = row();
        footer.pack_start(preview_day, Gtk::PACK_SHRINK);
        footer.pack_start(preview_night, Gtk::PACK_SHRINK);
        preview_night.get_style_context()->add_class("preview-night");
        preview_day.signal_clicked().connect([this] {
            safe([this] {
                preview_profile(false);
            });
        });
        preview_night.signal_clicked().connect([this] {
            safe([this] {
                preview_profile(true);
            });
        });
        divider(footer);
        button(footer, "Defaults", [this] {
            capture();
            profile() = initial_settings();
            show_profile();
        });
        button(footer, "Revert", [this] {
            reload();
        });
        divider(footer);
        duration.append("30", "30 minutes");
        duration.append("60", "1 hour");
        duration.append("120", "2 hours");
        duration.set_active(0);
        footer.pack_start(duration, Gtk::PACK_SHRINK);
        pause.set_size_request(110, -1);
        footer.pack_start(pause, Gtk::PACK_SHRINK);
        pause.signal_clicked().connect([this] {
            safe([this] {
                runtime(control.suspended() ? "enable" : "suspend");
            });
        });
        divider(footer);
        auto* apply = Gtk::manage(new Gtk::Button("Apply"));
        footer.pack_end(*apply, Gtk::PACK_SHRINK);
        apply->signal_clicked().connect([this] {
            safe([this] {
                apply_changes();
            });
        });
    }

    void connect_edits() {
        monitor.signal_changed().connect([this] {
            if (loading || monitor.get_active_row_number() < 0) {
                return;
            }
            safe([this] {
                capture();
                cancel_preview();
                auto selected = monitor.get_active_id().raw();
                outputs = monitors();
                if (selected != "*" && (!draft.independent || !attached(selected))) {
                    list_outputs();
                    show_profile();
                    return;
                }
                key = selected == "*" ? "" : selected;
                if (!key.empty()) {
                    draft.monitors.try_emplace(key, draft.defaults);
                }
                show_profile();
            });
        });
        independent.signal_toggled().connect([this] {
            if (loading) {
                return;
            }
            safe([this] {
                capture();
                cancel_preview();
                outputs = monitors();
                draft.independent = independent.get_active();
                key.clear();
                if (draft.independent && !outputs.empty()) {
                    key = outputs.front().name;
                }
                list_outputs();
                show_profile();
            });
        });
        auto update = sigc::mem_fun(*this, &Panel::refresh);
        solar.signal_toggled().connect(update);
        link.signal_toggled().connect(update);
        custom.signal_toggled().connect(update);
        locations.signal_changed().connect(update);
        day_gamma.front().signal_value_changed().connect(update);
        night_gamma.front().signal_value_changed().connect(update);
        high.signal_value_changed().connect(update);
        low.signal_value_changed().connect(update);
        for (auto& field : times) {
            field.watch(update);
        }
    }

public:
    Panel() : Gtk::Box(Gtk::ORIENTATION_VERTICAL, 5) {
        set_border_width(10);
        build_header();
        build_color_grid();
        build_schedule();
        build_controller();
        build_footer();
        connect_edits();
        display_changed = Gdk::Screen::get_default()->signal_monitors_changed().connect([this] {
            safe([this] {
                refresh_outputs();
            });
        });
        string warning;
        try {
            outputs = monitors();
        } catch (const std::exception& error) {
            warning = error.what();
        }
        try {
            reload();
        } catch (const std::exception& error) {
            warning = string(error.what()) + " Fix the file, then select Revert.";
            saved_text = encode(draft);
            list_outputs();
            show_profile();
        }
        try {
            control.sync(Control::Clock::now());
            show_suspension();
            if (control.suspended()) {
                status.set_text("Adjustment is temporarily suspended.");
            }
        } catch (const std::exception& error) {
            if (warning.empty()) {
                warning = error.what();
            }
        }
        if (!warning.empty()) {
            status.set_markup(error_markup(warning));
        }
        show_all_children();
    }

    ~Panel() override {
        display_changed.disconnect();
        try {
            cancel_preview();
        } catch (const std::exception& e) {
            std::cerr << e.what() << "\n";
        }
        expiry.disconnect();
    }

    bool close_allowed() {
        try {
            capture();
            if (encode(draft) == saved_text) {
                return true;
            }
        } catch (const std::exception&) {
            // An uncommitted or malformed draft can still be discarded.
        }
        return confirm(parent(), "Discard unapplied changes?");
    }

    void show_help() {
        help(parent());
    }
};

unsigned long socket_id(const string& value) {
    unsigned long id = 0;
    auto result = std::from_chars(value.data(), value.data() + value.size(), id);
    if (result.ec != std::errc {} || result.ptr != value.data() + value.size() || id == 0) {
        throw std::invalid_argument("Invalid XFCE socket ID.");
    }
    return id;
}
} // namespace
} // namespace editor

int main(int argc, char** argv) {
    using namespace editor;
    try {
        unsigned long socket = 0;
        for (int i = 1; i < argc; ++i) {
            string argument = argv[i];
            if (argument == "--socket-id" && i + 1 < argc) {
                socket = socket_id(argv[++i]);
            } else if (argument.rfind("--socket-id=", 0) == 0) {
                socket = socket_id(argument.substr(12));
            } else if (argument == "--version") {
                std::cout << "redshade 1.0\n";
                return 0;
            } else if (argument == "--help") {
                std::cout << "redshade [--socket-id ID]\n";
                return 0;
            } else {
                throw std::invalid_argument("Unknown option.");
            }
        }
        rs::unprivileged();
        int count = 1;
        Gtk::Main gtk(count, argv);
        Gtk::Window::set_default_icon_name("redshade");
        style_controls();
        Panel panel;
        std::unique_ptr<Gtk::Window> window;
        if (socket) {
            window = std::make_unique<Gtk::Plug>(socket);
        } else {
            window = std::make_unique<Gtk::Window>();
        }
        window->set_title("Redshade Settings");
        window->set_resizable(true);
        window->add(panel);
        window->signal_delete_event().connect(
            [&](GdkEventAny*) {
                return !panel.close_allowed();
            },
            false);
        window->signal_focus_in_event().connect(
            [&](GdkEventFocus*) {
                panel.reconcile_suspension();
                return false;
            },
            false);
        window->signal_key_press_event().connect(
            [&](GdkEventKey* event) {
                if (event->keyval != GDK_KEY_F1) {
                    return false;
                }
                panel.show_help();
                return true;
            },
            false);
        window->show_all();
        Gtk::Main::run(*window);
        if (panel.get_parent() == window.get()) {
            window->remove();
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "redshade: " << error.what() << '\n';
        return 1;
    }
}
