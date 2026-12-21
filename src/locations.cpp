// SPDX-License-Identifier: MIT
#include "atlas.hpp"
#include "widgets.hpp"
#include <algorithm>
#include <iomanip>
#include <sstream>

namespace editor {
namespace {
// The dropdown and the pin can update each other. During a programmatic
// change only the originating event is allowed to choose new coordinates.
class MapEditor : public Gtk::Dialog {
    Gtk::Entry title;
    Gtk::ComboBoxText timezone { true };
    Gtk::CheckButton match { "Match time zone" };
    Gtk::DrawingArea map;
    Gtk::SpinButton latitude, longitude;
    Gtk::Label note;
    bool filling = false;
    bool manual_name = false;
    std::optional<atlas::Point> pin;

    static const atlas::Places& places() {
        static const atlas::Places catalogue;
        return catalogue;
    }

    string selected_zone() {
        auto id = timezone.get_active_id().raw();
        if (id.empty() && timezone.get_entry()) {
            id = trim(timezone.get_entry()->get_text().raw());
        }
        return id == "System time zone" ? "system" : id;
    }

    void choose_zone(const string& id) {
        if (!timezone.set_active_id(id) && timezone.get_entry()) {
            timezone.set_active(-1);
            timezone.get_entry()->set_text(id);
        }
    }

    void locate(atlas::Point where) {
        filling = true;
        latitude.set_value(where.lat);
        longitude.set_value(where.lon);
        pin = where;
        filling = false;
        map.queue_draw();
    }

    void on_zone_selection() {
        if (filling || timezone.get_active_row_number() < 0) {
            return;
        }
        auto city = places().representative(selected_zone());
        if (!city) {
            return;
        }
        if (match.get_active()) {
            locate({ city->lat, city->lon });
        }
        if (!manual_name) {
            filling = true;
            title.set_text(city->name);
            filling = false;
        }
    }

    bool pick(GdkEventButton* event) {
        if (event->button != 1 || event->type != GDK_BUTTON_PRESS) {
            return false;
        }
        auto point = atlas::unproject(event->x, event->y, map.get_allocated_width(),
                                      map.get_allocated_height());
        if (!point) {
            return false;
        }
        auto suggestion = places().suggest(*point);
        locate(*point);
        filling = true;
        if (match.get_active()) {
            choose_zone(suggestion.zone);
        }
        if (!manual_name) {
            title.set_text(suggestion.name);
        }
        filling = false;
        return true;
    }

    void make_form() {
        auto* area = get_content_area();
        area->set_border_width(10);
        area->set_spacing(7);
        auto& details = *Gtk::make_managed<Gtk::Grid>();
        details.set_column_spacing(10);
        details.set_row_spacing(5);
        area->pack_start(details, Gtk::PACK_SHRINK);
        auto add_field = [&](int row, const string& caption, Gtk::Widget& widget) {
            details.attach(label(caption), 0, row);
            widget.set_hexpand(true);
            details.attach(widget, 1, row);
        };
        add_field(0, "Name", title);
        add_field(1, "Time zone", timezone);
        for (const auto& id : zones()) {
            timezone.append(id, id == "system" ? "System time zone" : id);
        }
        if (auto* entry = timezone.get_entry()) {
            auto completion = Gtk::EntryCompletion::create();
            completion->set_model(timezone.get_model());
            completion->set_text_column(0);
            entry->set_completion(completion);
        }

        map.set_size_request(500, 230);
        map.set_tooltip_text(
            "Click to position the pin. Green shading shows an approximate time band.");
        area->pack_start(map, Gtk::PACK_EXPAND_WIDGET);
        auto& coordinates = *Gtk::make_managed<Gtk::Box>(Gtk::ORIENTATION_HORIZONTAL, 8);
        area->pack_start(coordinates, Gtk::PACK_SHRINK);
        auto add_axis = [&](const string& caption, Gtk::SpinButton& field, int limit) {
            spin(field, -limit, limit, 0.01, 4, 10);
            coordinates.pack_start(label(caption), Gtk::PACK_SHRINK);
            coordinates.pack_start(field, Gtk::PACK_SHRINK);
        };
        add_axis("Latitude", latitude, 90);
        add_axis("Longitude", longitude, 180);
        coordinates.pack_end(match, Gtk::PACK_SHRINK);
        match.set_active(true);
        match.set_tooltip_text("Uncheck to choose the time zone and coordinates independently.");
        note.set_text("Click the map or enter coordinates. Check the suggested zone near borders.");
        note.set_line_wrap(true);
        note.set_xalign(0);
        area->pack_start(note, Gtk::PACK_SHRINK);
    }

    void connect_fields() {
        title.signal_changed().connect([this] {
            if (!filling) {
                manual_name = !title.get_text().empty();
            }
        });
        map.add_events(Gdk::BUTTON_PRESS_MASK);
        map.signal_button_press_event().connect(sigc::mem_fun(*this, &MapEditor::pick));
        map.signal_draw().connect([this](const Cairo::RefPtr<Cairo::Context>& painter) {
            atlas::draw(painter->cobj(), map.get_allocated_width(), map.get_allocated_height(),
                        pin);
            return true;
        });
        timezone.signal_changed().connect(sigc::mem_fun(*this, &MapEditor::on_zone_selection));
        auto update_marker = [this] {
            if (!filling) {
                pin = atlas::Point { latitude.get_value(), longitude.get_value() };
                map.queue_draw();
            }
        };
        latitude.signal_value_changed().connect(update_marker);
        longitude.signal_value_changed().connect(update_marker);
    }

public:
    MapEditor(Gtk::Window& owner, const Location& place)
        : Gtk::Dialog(place.name.empty() ? "Add Location" : "Edit Location", owner, true) {
        int width = 840, height = 560;
        auto screen = owner.get_display()->get_monitor_at_window(owner.get_window());
        if (screen) {
            Gdk::Rectangle available;
            screen->get_workarea(available);
            width = std::clamp(available.get_width() - 64, 540, width);
            height = std::clamp(available.get_height() - 80, 380, height);
        }
        set_default_size(width, height);
        set_resizable(true);
        make_form();
        add_button("Cancel", Gtk::RESPONSE_CANCEL);
        add_button("Save", Gtk::RESPONSE_OK);
        title.set_text(place.name);
        manual_name = !place.name.empty();
        choose_zone(place.zone);
        if (manual_name) {
            locate({ place.lat, place.lon });
        }
        connect_fields();
        show_all_children();
    }

    bool edit(Location& destination) {
        while (run() == Gtk::RESPONSE_OK) {
            string name = trim(title.get_text().raw());
            string zone = selected_zone();
            if (name.empty() || name.size() > 128 || name.find_first_of("\r\n\t") != string::npos) {
                msg(*this, "Enter a name of up to 128 bytes.");
                title.grab_focus();
            } else if (!rs::valid_zone(zone)) {
                msg(*this, "Choose a valid time zone.");
                timezone.grab_focus();
            } else {
                latitude.update();
                longitude.update();
                destination = { name, zone, latitude.get_value(), longitude.get_value() };
                return true;
            }
        }
        return false;
    }
};

// A TreeView presents an ordered, scrollable list. Store the display columns
// in GTK and the authoritative location data in a private draft until OK.
class LocationManager : public Gtk::Dialog {
    struct Columns : Gtk::TreeModel::ColumnRecord {
        Gtk::TreeModelColumn<int> position;
        Gtk::TreeModelColumn<Glib::ustring> name, zone, coordinates;

        Columns() {
            add(position);
            add(name);
            add(zone);
            add(coordinates);
        }
    } columns;

    Config draft;
    Glib::RefPtr<Gtk::ListStore> rows = Gtk::ListStore::create(columns);
    Gtk::TreeView list { rows };
    Gtk::ScrolledWindow scroll;
    Gtk::Box actions { Gtk::ORIENTATION_HORIZONTAL, 6 };
    Gtk::Button add { "Add…" }, edit { "Edit…" }, remove { "Remove" }, up { "↑" }, down { "↓" };

    int selected() {
        auto it = list.get_selection()->get_selected();
        if (!it) {
            return -1;
        }
        int position = (*it)[columns.position];
        return position - 1;
    }

    void update_buttons() {
        int index = selected();
        auto count = static_cast<int>(draft.locations.size());
        edit.set_sensitive(index >= 0);
        remove.set_sensitive(index >= 0);
        up.set_sensitive(index > 0);
        down.set_sensitive(index >= 0 && index + 1 < count);
        add.set_sensitive(count < rs::max_locations);
    }

    void populate(int index) {
        rows->clear();
        int number = 0;
        for (const auto& place : draft.locations) {
            auto row = *rows->append();
            row[columns.position] = ++number;
            row[columns.name] = place.name;
            row[columns.zone] = place.zone == "system" ? "System time zone" : place.zone;
            std::ostringstream coords;
            coords << std::fixed << std::setprecision(4) << place.lat << ", " << place.lon;
            row[columns.coordinates] = coords.str();
        }
        if (number > 0) {
            Gtk::TreeModel::Path path;
            path.push_back(std::clamp(index, 0, number - 1));
            list.set_cursor(path);
            list.scroll_to_row(path);
        }
        update_buttons();
    }

    void change(int index) {
        Location place;
        if (index >= 0) {
            place = draft.locations.at(index);
        }
        MapEditor dialog(*this, place);
        while (dialog.edit(place)) {
            bool duplicate = false;
            for (int i = 0; i < static_cast<int>(draft.locations.size()); ++i) {
                if (i != index && draft.locations.at(i).name == place.name) {
                    duplicate = true;
                }
            }
            if (duplicate) {
                msg(dialog, "A location with that name already exists.");
                continue;
            }
            if (index < 0) {
                index = static_cast<int>(draft.locations.size());
                draft.locations.push_back(place);
            } else {
                draft.locations.at(index) = place;
            }
            populate(index);
            break;
        }
    }

    void move(int delta) {
        int index = selected();
        if (index < 0) {
            return;
        }
        move_location(draft, index, delta);
        populate(index + delta);
    }

public:
    LocationManager(Gtk::Window& owner, const Config& source, int index)
        : Gtk::Dialog("Manage Locations", owner, true), draft(source) {
        set_default_size(610, 320);
        add_button("Cancel", Gtk::RESPONSE_CANCEL);
        add_button("OK", Gtk::RESPONSE_OK);
        auto* area = get_content_area();
        area->set_border_width(10);
        area->set_spacing(8);
        area->pack_start(scroll, Gtk::PACK_EXPAND_WIDGET);
        scroll.set_policy(Gtk::POLICY_AUTOMATIC, Gtk::POLICY_AUTOMATIC);
        scroll.set_shadow_type(Gtk::SHADOW_IN);
        scroll.add(list);
        list.append_column("#", columns.position);
        list.append_column("Location", columns.name);
        list.append_column("Time zone", columns.zone);
        list.append_column("Latitude, longitude", columns.coordinates);
        list.get_column(1)->set_expand(true);
        list.get_selection()->set_mode(Gtk::SELECTION_SINGLE);
        list.get_selection()->signal_changed().connect([this] {
            update_buttons();
        });
        list.signal_row_activated().connect(
            [this](const Gtk::TreeModel::Path&, Gtk::TreeViewColumn*) {
                if (selected() >= 0) {
                    change(selected());
                }
            });
        area->pack_start(actions, Gtk::PACK_SHRINK);
        for (auto* button : { &add, &edit, &remove }) {
            actions.pack_start(*button, Gtk::PACK_SHRINK);
        }
        actions.pack_end(down, Gtk::PACK_SHRINK);
        actions.pack_end(up, Gtk::PACK_SHRINK);
        up.set_tooltip_text("Move selected location up");
        down.set_tooltip_text("Move selected location down");
        add.signal_clicked().connect([this] {
            change(-1);
        });
        edit.signal_clicked().connect([this] {
            if (selected() >= 0) {
                change(selected());
            }
        });
        remove.signal_clicked().connect([this] {
            int index = selected();
            if (index < 0) {
                return;
            }
            remove_location(draft, index);
            populate(index);
        });
        up.signal_clicked().connect([this] {
            move(-1);
        });
        down.signal_clicked().connect([this] {
            move(1);
        });
        show_all_children();
        populate(index);
    }

    bool commit(Config& result) {
        if (run() != Gtk::RESPONSE_OK) {
            return false;
        }
        result = std::move(draft);
        return true;
    }
};
} // namespace

bool manage_locations(Gtk::Window& owner, Config& config, int selected) {
    LocationManager manager(owner, config, selected);
    return manager.commit(config);
}
} // namespace editor
