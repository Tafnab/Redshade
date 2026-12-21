// SPDX-License-Identifier: MIT
#include "controller.hpp"
#include "security.hpp"

namespace {
void help() {
    std::cout << "redshaded [-c FILE] [-v] [--check-config | --list-monitors | -p]\nDefault: "
                 "~/.config/redshade/redshade.conf. Foreground engine. HUP reloads; USR1 toggles; "
                 "INT/TERM restores and exits.\nControl running engine: --status | --enable | "
                 "--disable | --toggle | --suspend MINUTES | --reload | --stop | --enable-monitor "
                 "NAME | --disable-monitor NAME | --reset-monitor NAME\n";
}

} // namespace

int main(int argc, char** argv) {
    try {
        std::string path, mode, cmd;
        bool verbose = false;
        for (int i = 1; i < argc; ++i) {
            std::string a(argv[i]);
            if (a == "-h" || a == "--help") {
                help();
                return 0;
            }
            if (a == "-V" || a == "--version") {
                std::cout << "redshaded 1.0\n";
                return 0;
            }
            if (a == "-c" || a == "--config") {
                if (i + 1 >= argc) {
                    throw std::runtime_error("missing configuration path");
                }
                path = argv[++i];
            } else if (a == "-v") {
                verbose = true;
            } else if (a == "--check-config" || a == "--list-monitors" || a == "-p") {
                if (!mode.empty() || !cmd.empty()) {
                    throw std::runtime_error("conflicting modes");
                }
                mode = a;
            } else if (a == "--suspend" || a == "--status" || a == "--enable" || a == "--disable" ||
                       a == "--toggle" || a == "--reload" || a == "--stop" ||
                       a == "--enable-monitor" || a == "--disable-monitor" ||
                       a == "--reset-monitor") {
                if (!mode.empty() || !cmd.empty()) {
                    throw std::runtime_error("conflicting modes");
                }
                cmd = a.substr(2);
                if (a == "--suspend") {
                    if (i + 1 >= argc) {
                        throw std::runtime_error("Missing duration in minutes.");
                    }
                    cmd += " " + std::to_string(rs::duration_minutes(argv[++i]));
                }
                if (a.find("-monitor") != a.npos) {
                    if (i + 1 >= argc || !rs::valid_output_name(argv[i + 1])) {
                        throw std::runtime_error("invalid output name");
                    }
                    cmd += ' ';
                    cmd += argv[++i];
                }
            } else {
                throw std::runtime_error("unknown argument");
            }
        }
        rs::unprivileged();
        if (!cmd.empty()) {
            auto reply = rs::request(cmd);
            std::cout << reply;
            return reply.rfind("ERR\t", 0) == 0 ? 1 : 0;
        }
        const bool standard_path = path.empty();
        if (path.empty()) {
            path = rs::config_path();
        }
        if (mode == "--list-monitors") {
            rs::Randr display;
            display.list();
            return 0;
        }
        path = std::filesystem::absolute(path).lexically_normal().string();
        // Preview must work before the first Apply without creating a file.
        rs::Config cfg;
        if (!standard_path || mode == "--check-config" ||
            std::filesystem::symlink_status(path).type() != std::filesystem::file_type::not_found) {
            cfg = rs::load(path);
        } else {
            cfg.defaults = rs::initial_settings();
        }
        if (mode == "--check-config") {
            std::cout << "Configuration valid: " << cfg.monitors.size() << " monitor sections\n";
            return 0;
        }
        if (mode == "-p") {
            auto print = [&](const std::string& name, const rs::Settings& s) {
                std::cout << name << ": " << color(rs::target(s, cfg, std::time(nullptr)))
                          << ", enabled " << s.enabled << '\n';
            };
            print("Common", cfg.defaults);
            if (!cfg.independent) {
                return 0;
            }
            for (auto& [n, s] : cfg.monitors) {
                print(n, s);
            }
            return 0;
        }
        // Only signalfd consumes these signals. No I/O runs in a signal handler.
        sigset_t mask;
        if (sigemptyset(&mask) || sigaddset(&mask, SIGHUP) || sigaddset(&mask, SIGUSR1) ||
            sigaddset(&mask, SIGINT) || sigaddset(&mask, SIGTERM) ||
            sigprocmask(SIG_BLOCK, &mask, nullptr)) {
            throw std::runtime_error("cannot block signals");
        }
        FD fd { signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK) };
        if (fd.n < 0) {
            throw std::runtime_error("cannot create signalfd");
        }

        // Claim the session before changing any gamma ramps. The controller
        // and display are destroyed before the session name is released.
        rs::ControlServer server;
        rs::Randr display;
        Controller controller(std::move(path), std::move(cfg), display);
        controller.run(fd, server, verbose);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "redshaded: " << e.what() << '\n';
        return 1;
    }
}
