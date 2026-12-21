// SPDX-License-Identifier: MIT
#pragma once
#include "model.hpp"
#include <gtkmm.h>

namespace editor {
Gtk::Label& label(const string& text, bool bold = false);
void spin(Gtk::SpinButton& widget, double low, double high, double step, int digits, int width = 6);
Glib::ustring error_markup(const string& message);
void msg(Gtk::Window& owner, const string& text);
bool confirm(Gtk::Window& owner, const string& text);
bool manage_locations(Gtk::Window& owner, Config& config, int selected);
void help(Gtk::Window& owner);
void show_text(Gtk::Window& owner, const string& title, const string& body);
void advanced(Gtk::Window& owner, Settings& profile);
void style_controls();
} // namespace editor
