#include "core.hpp"
#include "ipc.hpp"
#include "security.hpp"
#include "session.hpp"
#include <charconv>
#include <ctime>
#include <filesystem>
#include <gtk/gtk.h>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <unistd.h>
#include <vector>

#include "tray-events.hpp"

namespace {
using Fields = std::vector<std::string>;

Fields split(const std::string& s) {
    Fields r;
    std::size_t a = 0;
    for (;;) {
        auto b = s.find('\t', a);
        r.push_back(s.substr(a, b == s.npos ? b : b - a));
        if (b == s.npos) {
            break;
        }
        a = b + 1;
    }
    return r;
}

struct Monitor {
    std::string name, crtc, source, state, target, day, night, schedule, fade, preserve;
    bool configured = false, requested = false, effective = false;
};

struct Snapshot {
    bool running = false, enabled = false;
    std::string error;
    std::map<std::string, std::string> meta;
    std::vector<Fields> metadata, offline;
    std::vector<Monitor> monitors;
};

// Keep a snapshot only after all records have been decoded. An unavailable
// daemon or truncated response must never leave the old checkboxes actionable.
Snapshot snapshot() {
    Snapshot s;
    try {
        auto reply = rs::request("status");
        std::istringstream in(reply);
        std::string line;
        if (!std::getline(in, line) || line != "OK\tstatus-v1") {
            throw std::runtime_error("unsupported status response: " + rs::field(line));
        }
        while (std::getline(in, line)) {
            auto f = split(line);
            if (f.empty()) {
                continue;
            }
            if (f.at(0) == "META" && f.size() == 3) {
                s.meta.insert_or_assign(f.at(1), f.at(2));
                s.metadata.push_back(f);
            } else if (f.at(0) == "MON" && f.size() == 14 && s.monitors.size() < 255) {
                s.monitors.push_back({ f.at(1), f.at(2), f.at(6), f.at(7), f.at(8), f.at(9),
                                       f.at(10), f.at(11), f.at(12), f.at(13), f.at(3) == "1",
                                       f.at(4) == "1", f.at(5) == "1" });
            } else if (f.at(0) == "OFFLINE" && f.size() == 6 && s.offline.size() < 255) {
                s.offline.push_back(f);
            } else {
                throw std::runtime_error("malformed engine status");
            }
        }
        s.enabled = s.meta.at("Global enabled") == "1";
        s.running = true;
    } catch (const std::exception& e) {
        s = Snapshot {};
        s.error = e.what();
    }
    return s;
}

std::string yes(bool v) {
    return v ? "Yes" : "No";
}

std::string information(const Snapshot& s, const std::string& config) {
    std::ostringstream o;
    if (!s.running) {
        o << "Redshade engine not connected\n\n"
          << s.error << "\n\nConfiguration for a new engine: " << config
          << "\nStart the engine from the tray menu, or run redshaded in a terminal.\n";
        return o.str();
    }
    o << "RUNNING ENGINE\n";
    for (const auto& f : s.metadata) {
        o << f.at(1) << ": "
          << (f.at(1) == "Global enabled" || f.at(1) == "Common enabled" ? yes(f.at(2) == "1")
                                                                         : f.at(2))
          << '\n';
    }
    o << "\nACTIVE OUTPUTS\n";
    if (s.monitors.empty()) {
        o << "None\n";
    }
    for (const auto& m : s.monitors) {
        o << "\n"
          << m.name << " (CRTC " << m.crtc << ")\n  Configured enabled: " << yes(m.configured)
          << "\n  Requested enabled: " << yes(m.requested) << " (" << m.source
          << ")\n  Effective enabled: " << yes(m.effective) << "\n  Gamma state: " << m.state
          << "\n  Current target: " << m.target << "\n  Day: " << m.day << "\n  Night: " << m.night
          << "\n  Schedule: " << m.schedule << "\n  Fade / preserve: " << m.fade << " / "
          << m.preserve << '\n';
    }
    if (!s.offline.empty()) {
        o << "\nCONFIGURED BUT INACTIVE OUTPUTS\n";
        for (const auto& f : s.offline) {
            o << f.at(1) << ": enabled " << yes(f.at(2) == "1") << "\n  Day: " << f.at(3)
              << "\n  Night: " << f.at(4) << "\n  Schedule: " << f.at(5) << '\n';
        }
    }
    o << "\nColor targets are calculated by the engine, not measured screen output.\nGamma "
         "state describes the last tracked adjustment; see Update error above.\n";
    return o.str();
}

class Tray {
    GtkStatusIcon* icon = nullptr;
    GtkWidget* menu = nullptr;
    GtkWidget* dialog = nullptr;
    GtkTextBuffer* info = nullptr;
    guint timer = 0;
    unsigned refresh_interval = 0;
    std::string config;
    Snapshot status;
    guint wake = 0;
    guint pending = 0;

    // GTK owns each action until the menu item is destroyed.
    struct Action {
        Tray* tray;
        std::string command;
    };

    static void destroy_action(gpointer data, GClosure*) {
        delete static_cast<Action*>(data);
    }

    static void activated(GtkWidget*, gpointer data) {
        auto* a = static_cast<Action*>(data);
        auto command = a->command;
        auto* tray = a->tray;
        try {
            tray->action(command);
        } catch (const std::exception& e) {
            tray->error(e.what());
        }
    }

    void bind(GtkWidget* item, const std::string& command) {
        g_signal_connect_data(item, "activate", G_CALLBACK(activated), new Action { this, command },
                              destroy_action, GConnectFlags(0));
    }

    GtkWidget* item(GtkWidget* parent, const std::string& text, const std::string& command,
                    bool sensitive = true) {
        auto* w = gtk_menu_item_new_with_label(text.c_str());
        gtk_menu_shell_append(GTK_MENU_SHELL(parent), w);
        gtk_widget_set_sensitive(w, sensitive);
        if (!command.empty()) {
            bind(w, command);
        }
        return w;
    }

    void separator(GtkWidget* parent) {
        gtk_menu_shell_append(GTK_MENU_SHELL(parent), gtk_separator_menu_item_new());
    }

    void start() {
        rs::start_daemon(config == rs::config_path() ? std::string {} : config);
        refresh();
    }

    // A one-shot refresh follows a suspension initiated from the tray.
    static gboolean expired(gpointer data) {
        auto* tray = static_cast<Tray*>(data);
        tray->wake = 0;
        tray->refresh();
        return G_SOURCE_REMOVE;
    }

    void error(const std::string& text) {
        auto* w = gtk_message_dialog_new(dialog ? GTK_WINDOW(dialog) : nullptr, GTK_DIALOG_MODAL,
                                         GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", text.c_str());
        gtk_dialog_run(GTK_DIALOG(w));
        gtk_widget_destroy(w);
    }

    void refresh() {
        status = snapshot();
        std::string tooltip;
        if (wake) {
            g_source_remove(wake);
            wake = 0;
        }
        const char* theme = "redshade";
        if (!status.running) {
            theme = "redshade-stopped";
            tooltip = "Redshade: engine not connected";
        } else if (!status.enabled) {
            theme = "redshade-paused";
            const auto remaining = status.meta.find("Suspension remaining (seconds)");
            bool suspended = remaining != status.meta.end() && remaining->second != "0";
            if (suspended) {
                unsigned seconds = 0;
                const auto& value = remaining->second;
                auto parsed = std::from_chars(value.data(), value.data() + value.size(), seconds);
                if (parsed.ec == std::errc {} && seconds && seconds <= 7200) {
                    wake = g_timeout_add_seconds(seconds + 1, expired, this);
                }
            }
            tooltip = suspended ? "Redshade: temporarily suspended" : "Redshade: globally disabled";
        } else {
            unsigned active = 0;
            for (const auto& m : status.monitors) {
                if (m.effective) {
                    ++active;
                }
            }
            tooltip = "Redshade: " + std::to_string(active) + " / " +
                      std::to_string(status.monitors.size()) + " outputs enabled";
            if (active == 0) {
                theme = "redshade-paused";
            }
            if (status.meta.count("Update error") && status.meta.at("Update error") != "None") {
                theme = "redshade-stopped";
            }
        }
        gtk_status_icon_set_from_icon_name(icon, theme);
        tooltip += " (last queried status)";
        gtk_status_icon_set_tooltip_text(icon, tooltip.c_str());
        if (info) {
            auto text = information(status, config);
            std::time_t now = std::time(nullptr);
            std::tm local {};
            char stamp[64] {};
            if (localtime_r(&now, &local) &&
                std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S %Z", &local)) {
                text = "Snapshot: " + std::string(stamp) + "\n\n" + text;
            }
            gtk_text_buffer_set_text(info, text.c_str(), static_cast<gint>(text.size()));
        }
    }

    // The optional timer belongs to this dialog. It cannot keep polling once
    // the user closes the information window.
    void show_info() {
        if (dialog) {
            gtk_window_present(GTK_WINDOW(dialog));
            return;
        }
        dialog = gtk_dialog_new_with_buttons(
            "Redshade information", nullptr, GTK_DIALOG_DESTROY_WITH_PARENT, "Refresh",
            GTK_RESPONSE_APPLY, "Close", GTK_RESPONSE_CLOSE, nullptr);
        gtk_window_set_default_size(GTK_WINDOW(dialog), 640, 560);
        auto* area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
        auto* scroll = gtk_scrolled_window_new(nullptr, nullptr);
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC,
                                       GTK_POLICY_AUTOMATIC);
        gtk_box_pack_start(GTK_BOX(area), scroll, TRUE, TRUE, 8);
        auto* view = gtk_text_view_new();
        gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
        gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
        gtk_container_add(GTK_CONTAINER(scroll), view);
        info = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
        refresh();
        gtk_widget_show_all(dialog);
        if (refresh_interval) {
            timer = g_timeout_add_seconds(refresh_interval, tick, this);
        }
        while (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_APPLY) {
            refresh();
        }
        if (timer) {
            g_source_remove(timer);
            timer = 0;
        }
        info = nullptr;
        auto* old = dialog;
        dialog = nullptr;
        gtk_widget_destroy(old);
    }

    void action(const std::string& command) {
        if (command == "settings") {
            rs::launch("redshade");
            return;
        }
        if (command == "info") {
            show_info();
            return;
        }
        if (command == "quit") {
            if (dialog) {
                gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
            }
            gtk_main_quit();
            return;
        }
        if (command == "start") {
            start();
            return;
        }
        auto reply = rs::request(command);
        if (reply.rfind("OK\t", 0) != 0) {
            throw std::runtime_error(rs::field(reply));
        }
        refresh();
    }

    // Query once when opening the menu so external changes appear without
    // a permanently running status timer.
    void popup(guint button, guint time) {
        refresh();
        if (menu) {
            gtk_widget_destroy(menu);
        }
        menu = gtk_menu_new();
        item(menu, "Settings…", "settings");
        if (!status.running) {
            item(menu, "Start Controller", "start");
        } else if (!status.enabled) {
            item(menu, "Reactivate", "enable");
        } else {
            auto* suspend = item(menu, "Suspend", "");
            auto* times = gtk_menu_new();
            gtk_menu_item_set_submenu(GTK_MENU_ITEM(suspend), times);
            item(times, "30 minutes", "suspend 30");
            item(times, "1 hour", "suspend 60");
            item(times, "2 hours", "suspend 120");
        }
        item(menu, "Information…", "info");
        separator(menu);
        item(menu, "Quit Tray", "quit");
        gtk_widget_show_all(menu);
        gtk_menu_popup(GTK_MENU(menu), nullptr, nullptr, gtk_status_icon_position_menu, icon,
                       button, time);
    }

    static gboolean tick(gpointer data) {
        auto* t = static_cast<Tray*>(data);
        try {
            t->refresh();
        } catch (const std::exception& e) {
            std::cerr << e.what() << '\n';
        }
        return G_SOURCE_CONTINUE;
    }

    static void clicked(GtkStatusIcon*, gpointer data) {
        auto* t = static_cast<Tray*>(data);
        try {
            t->action("settings");
        } catch (const std::exception& e) {
            t->error(e.what());
        }
    }

    static void context(GtkStatusIcon*, guint button, guint time, gpointer data) {
        auto* t = static_cast<Tray*>(data);
        try {
            t->popup(button, time);
        } catch (const std::exception& e) {
            t->error(e.what());
        }
    }

public:
    static gboolean on_change(GtkWidget*, GdkEventProperty* event, gpointer data) {
        auto* tray = static_cast<Tray*>(data);
        if (event->atom == gdk_atom_intern_static_string(rs::changed_name) && !tray->pending) {
            // Coalesce bursts and allow Stop to finish restoring the ramps.
            tray->pending = g_timeout_add(
                300,
                [](gpointer context) -> gboolean {
                    auto* self = static_cast<Tray*>(context);
                    self->pending = 0;
                    self->refresh();
                    return G_SOURCE_REMOVE;
                },
                data);
        }
        return FALSE;
    }

    Tray(std::string file, unsigned interval)
        : refresh_interval(interval), config(std::move(file)) {
        icon = gtk_status_icon_new_from_icon_name("redshade");
        gtk_status_icon_set_title(icon, "Redshade");
        gtk_status_icon_set_visible(icon, TRUE);
        g_signal_connect(icon, "activate", G_CALLBACK(clicked), this);
        g_signal_connect(icon, "popup-menu", G_CALLBACK(context), this);
        refresh();
    }

    ~Tray() {
        if (pending) {
            g_source_remove(pending);
        }
        if (wake) {
            g_source_remove(wake);
        }
        if (timer) {
            g_source_remove(timer);
        }
        if (menu) {
            gtk_widget_destroy(menu);
        }
        if (icon) {
            g_object_unref(icon);
        }
    }

    void run(bool launch, bool show) {
        if (launch && !status.running) {
            try {
                start();
            } catch (const std::exception& e) {
                error(e.what());
            }
        }
        if (show) {
            show_info();
        }
        gtk_main();
    }
};
} // namespace

int main(int argc, char** argv) {
    try {
        std::string file;
        bool start = false, info = false;
        unsigned interval = 0;
        for (int i = 1; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--help" || a == "-h") {
                std::cout << "redshade-gtk [-c FILE] [--start] [--info] [--refresh-interval "
                             "SECONDS]\nAutomatic refresh: 0 (default, off), or 5–3600 seconds, "
                             "only while Information is open.\nAttaches to the engine on DISPLAY. "
                             "--start launches the sibling redshaded executable if needed.\n";
                return 0;
            }
            if (a == "--version") {
                std::cout << "redshade-gtk 1.0\n";
                return 0;
            }
            if (a == "-c" || a == "--config") {
                if (i + 1 >= argc) {
                    throw std::runtime_error("missing config path");
                }
                file = argv[++i];
            } else if (a == "--refresh-interval") {
                if (i + 1 >= argc) {
                    throw std::runtime_error("missing refresh interval");
                }
                std::string v = argv[++i];
                auto result = std::from_chars(v.data(), v.data() + v.size(), interval);
                if (result.ec != std::errc {} || result.ptr != v.data() + v.size() ||
                    (interval != 0 && (interval < 5 || interval > 3600))) {
                    throw std::runtime_error("refresh interval must be 0 or 5–3600 seconds");
                }
            } else if (a == "--start") {
                start = true;
            } else if (a == "--info") {
                info = true;
            } else {
                throw std::runtime_error("unknown argument");
            }
        }
        rs::unprivileged();
        if (file.empty()) {
            file = rs::config_path();
        }
        auto config = std::filesystem::absolute(file).lexically_normal().string();
        if (!gtk_init_check(nullptr, nullptr)) {
            throw std::runtime_error("cannot initialize GTK3 display");
        }
        gtk_window_set_default_icon_name("redshade");
        // Own one tray selection per X screen. A second launcher can still
        // bring up the daemon if a previous tray survived a manual Stop.
        auto selection = gdk_atom_intern_static_string(rs::tray_name);
        if (rs::notify_tray()) {
            if (start) {
                rs::start_daemon(file == rs::config_path() ? std::string {} : file);
                rs::notify_tray();
            }
            return 0;
        }
        auto* owner = gtk_invisible_new();
        gtk_widget_add_events(owner, GDK_PROPERTY_CHANGE_MASK);
        gtk_widget_realize(owner);
        if (!gtk_selection_owner_set(owner, selection, GDK_CURRENT_TIME)) {
            return 1;
        }
        Tray t(config, interval);
        g_signal_connect(owner, "property-notify-event", G_CALLBACK(Tray::on_change), &t);
        t.run(start, info);
        gtk_widget_destroy(owner);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "redshade-gtk: " << e.what() << '\n';
        return 1;
    }
}
