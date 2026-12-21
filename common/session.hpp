// SPDX-License-Identifier: MIT
#pragma once
#include "ipc.hpp"
#include <filesystem>
#include <glib.h>
#include <vector>

namespace rs {
// Always launch the installed sibling. No shell, PATH search or executable
// name taken from a configuration file is involved.
inline std::filesystem::path sibling(const char* program) {
    return std::filesystem::read_symlink("/proc/self/exe").parent_path() / program;
}

inline void launch(const char* program, const std::string& config = {}) {
    auto executable = sibling(program).string();
    std::vector<char*> args { executable.data() };
    std::string option = "-c";
    if (!config.empty()) {
        args.push_back(option.data());
        args.push_back(const_cast<char*>(config.c_str()));
    }
    args.push_back(nullptr);
    GError* error = nullptr;
    if (!g_spawn_async(nullptr, args.data(), nullptr, G_SPAWN_STDOUT_TO_DEV_NULL, nullptr, nullptr,
                       nullptr, &error)) {
        std::string reason = error ? error->message : "Could not start Redshade.";
        g_clear_error(&error);
        throw std::runtime_error(reason);
    }
}

inline std::string command(const std::string& message) {
    const auto reply = request(message);
    if (reply.rfind("OK\t", 0) != 0) {
        throw std::runtime_error(field(reply));
    }
    return reply;
}

inline bool running() {
    try {
        command("state");
        return true;
    } catch (const Offline&) {
        return false;
    }
}

// Check readiness only during the bounded startup handshake.
inline void start_daemon(const std::string& file = {}) {
    if (running()) {
        return;
    }
    launch("redshaded", file);
    for (int attempt = 0; attempt < 40; ++attempt) {
        g_usleep(50000);
        if (running()) {
            return;
        }
    }
    throw std::runtime_error("redshaded failed to start. Check the configuration and X11 session.");
}
} // namespace rs
