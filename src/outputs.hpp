// SPDX-License-Identifier: MIT
#pragma once
#include "model.hpp"
#include <gtkmm.h>
#include <memory>

namespace editor {
std::vector<Output> monitors();

// Each label is a short-lived, non-focusing GTK window. Identification never
// writes a gamma table and never requires a running controller.
class Identifiers {
public:
    void show();
    ~Identifiers();

private:
    std::vector<std::unique_ptr<Gtk::Window>> labels;
    sigc::connection timeout;
};
} // namespace editor
