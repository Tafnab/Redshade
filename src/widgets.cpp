// SPDX-License-Identifier: MIT
#include "widgets.hpp"
#include <algorithm>
#include <iomanip>
#include <sstream>

namespace editor {
Gtk::Label& label(const string& caption, bool bold) {
    auto& text = *Gtk::make_managed<Gtk::Label>(caption);
    text.set_xalign(0.0);
    if (bold) {
        auto weight = Pango::Attribute::create_attr_weight(Pango::WEIGHT_BOLD);
        Pango::AttrList attributes;
        attributes.insert(weight);
        text.set_attributes(attributes);
    }
    return text;
}

void spin(Gtk::SpinButton& field, double minimum, double maximum, double step, int places,
          int width) {
    auto bounds = Gtk::Adjustment::create(minimum, minimum, maximum, step, 10 * step);
    field.configure(bounds, step, places);
    field.set_width_chars(width);
    field.set_update_policy(Gtk::UPDATE_IF_VALID);
    field.set_numeric();
}

Glib::ustring error_markup(const string& message) {
    // File names and error strings must remain literal text in Pango markup.
    return "<b><span foreground='#d42a31'>" + Glib::Markup::escape_text(message) + "</span></b>";
}

void msg(Gtk::Window& owner, const string& text) {
    Gtk::MessageDialog problem(owner, error_markup(text), true, Gtk::MESSAGE_ERROR,
                               Gtk::BUTTONS_CLOSE);
    problem.set_title("Redshade");
    problem.run();
}

bool confirm(Gtk::Window& owner, const string& question) {
    Gtk::MessageDialog prompt(owner, question, false, Gtk::MESSAGE_QUESTION, Gtk::BUTTONS_NONE);
    prompt.add_button("Cancel", Gtk::RESPONSE_CANCEL);
    prompt.add_button("Continue", Gtk::RESPONSE_ACCEPT);
    prompt.set_default_response(Gtk::RESPONSE_CANCEL);
    return prompt.run() == Gtk::RESPONSE_ACCEPT;
}

// CSS is scoped to named controls. Removing "reactivate" restores the current
// theme's normal Suspend button, including in dark or high-contrast themes.
void style_controls() {
    auto css = Gtk::CssProvider::create();
    css->load_from_data(R"CSS(
        button.preview-night, button.preview-night label {
            color: white;
            text-shadow: none;
        }
        button.preview-night {
            background-image: none;
            background-color: #24344e;
            border-color: #142439;
        }
        button.preview-night:hover { background-color: #344966; }
        button.preview-night:active { background-color: #142439; }
        button.reactivate, button.reactivate label {
            color: white;
            text-shadow: none;
            font-weight: bold;
        }
        button.reactivate {
            background-image: none;
            background-color: #086b53;
            border-color: #05543f;
        }
        button.reactivate:hover { background-color: #087d61; }
        button.reactivate:active { background-color: #05543f; }
        .button-divider { margin: 3px 4px; min-width: 1px; }
    )CSS");
    Gtk::StyleContext::add_provider_for_screen(Gdk::Screen::get_default(), css,
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

void show_text(Gtk::Window& owner, const string& title, const string& body) {
    Gtk::Dialog dialog(title, owner, true);
    dialog.add_button("Close", Gtk::RESPONSE_CLOSE);
    Gtk::Label text(body);
    text.set_selectable(true);
    text.set_xalign(0);
    text.override_font(Pango::FontDescription("Monospace 10"));
    dialog.get_content_area()->set_border_width(16);
    dialog.get_content_area()->pack_start(text);
    dialog.show_all_children();
    dialog.run();
}

void advanced(Gtk::Window& owner, Settings& profile) {
    Gtk::Dialog dialog("Advanced Settings", owner, true);
    dialog.add_button("Cancel", Gtk::RESPONSE_CANCEL);
    dialog.add_button("OK", Gtk::RESPONSE_OK);
    auto* area = dialog.get_content_area();
    area->set_border_width(12);
    area->set_spacing(8);
    Gtk::CheckButton enabled("Enable adjustment for this profile");
    Gtk::CheckButton preserve("Preserve existing gamma calibration");
    enabled.set_active(profile.enabled);
    preserve.set_active(profile.preserve);
    area->pack_start(enabled);
    area->pack_start(preserve);
    area->pack_start(label("These options are saved with the selected profile."));
    dialog.show_all_children();
    if (dialog.run() == Gtk::RESPONSE_OK) {
        profile.enabled = enabled.get_active();
        profile.preserve = preserve.get_active();
    }
}

void help(Gtk::Window& parent) {
    const std::vector<std::pair<string, string>> data = {
        { "Overview",
          "The Redshade Settings configurator gives you graphical control over all the options for "
          "the Redshade monitor color control deamon (redshaded). "
          "The redshaded daemon controls the brightness and color temperature of your monitors to "
          "give you a reddened display at night, or whenever you choose. "
          "The configurator dialog modifies your personal Redshade configuration file located at "
          "~/.config/redshade/redshade.conf. "
          "The Apply button at the lower right causes this file to be written with the new "
          "settings you have selected. The Revert revert button reloads the previous file and "
          "resets the controls in the dialog to those in the previous file. Defaults resets the "
          "selected profile. "
          "The configurator can also demonstrate the settings you have selected, control the "
          "redshade daemon, and suspend redshade activity for a given time period." },
        { "Monitor profiles",
          "Typically, all monitors will receive the same color adjustments. However, if you check "
          "the Independent settings checkbox, a section for each output will be created, and they"
          " will be controlled with independent settings. When this box is checked, the monitor "
          "dropdown menu becomes active. Choose an output from the dropdown menu to edit it. "
          "The default profile supplies settings for new outputs. Applying in shared mode removes "
          "the individual sections. Identify shows the output names and refreshes the list." },
        { "Day and night", "Lower temperatures give warmer colors. Brightness scales the gamma "
                           "ramp. Link RGB gamma copies the red channel to green and blue. Preview "
                           "shows the proposed values without changing the display." },
        { "Schedules", "There are two basic modes to control when Redshade goes into night time "
                       "mode. The most basic is the local time schedule set by your machine. "
                       "This is the Fixed times section. However, the Solare Elevation option "
                       "automatically adjusts for time of year. "
                       "You can even add custom elevations so that the daytime mode occurs after "
                       "sunrise, and night time mode occurs after twilight. "
                       "The normal thresholds are +3 and −6 degrees. "
                       "The Solar elevation will not be active until a Location is set. "
                       "Fade controls the short transition when adjustment changes." },
        { "Location/time zone",
          "The dropdown list of locations is initially set to None. To add locations, click the "
          "Manage.. button to the right, then click the Add button. "
          "Click on the map closest to your location to select a location.  You may enlarge the "
          "map by dragging the window corner. "
          "The Manage dialog allows you to add, edit, remove or reorder places. Click OK on the "
          "Manage Locations dialog to return to the Redshade configurator. "
          "Once locations have been recorded, you may change them by selecting the Location/time "
          "zone dropdown menu. "
          "Removing all locations changes affected "
          "profiles to None and the schedule back to fixed times." },
        { "Controller",
          "Enable, Disable and Stop Controller address an already running "
          "redshade-daemon. Suspend restores the original colors for 30, 60 or 120 "
          "minutes. Reactivate and Enable cancel the timer. If the daemon is absent, "
          "only a local countdown is shown. Suspend ends when the configurator closes." },
        { "Adjustment method",
          "Automatic and XRandR currently use XRandR. Advanced controls calibration and profile "
          "enablement. Start at login configures your system to start the Redshade daemon at your "
          "next login. " }
    };
    Gtk::Dialog dialog("Redshade Help", parent, true);
    dialog.set_default_size(620, 465);
    dialog.add_button("Close", Gtk::RESPONSE_CLOSE);
    Gtk::ScrolledWindow scroll;
    Gtk::Box chapters(Gtk::ORIENTATION_VERTICAL, 8);
    chapters.set_border_width(14);
    for (const auto& [title, body] : data) {
        chapters.pack_start(label(title, true), Gtk::PACK_SHRINK);
        auto& paragraph = label(body);
        paragraph.set_line_wrap(true);
        paragraph.set_max_width_chars(70);
        paragraph.set_selectable(true);
        paragraph.set_margin_bottom(7);
        chapters.pack_start(paragraph, Gtk::PACK_SHRINK);
    }
    scroll.set_policy(Gtk::POLICY_NEVER, Gtk::POLICY_AUTOMATIC);
    scroll.add(chapters);
    dialog.get_content_area()->pack_start(scroll);
    dialog.show_all_children();
    // Set focus outside the selectable paragraphs before GTK scrolls to it.
    // Reset once after layout, regardless of how the dialog was opened.
    dialog.get_widget_for_response(Gtk::RESPONSE_CLOSE)->grab_focus();
    auto reset = Glib::signal_idle().connect([&scroll] {
        auto position = scroll.get_vadjustment();
        position->set_value(position->get_lower());
        return false;
    });
    dialog.run();
    reset.disconnect();
}
} // namespace editor
