#pragma once
#include <functional>
#include <stdexcept>
#include <string>

namespace rs {
constexpr std::size_t request_limit = 512, reply_limit = 180000;

// Linux abstract Unix socket, unique to user and X server. Peer UID checked both ways.
class Offline : public std::runtime_error {
public:
    Offline() : std::runtime_error("Redshade daemon is not running.") {
    }
};

class ControlServer {
    int fd = -1;

public:
    ControlServer();
    ~ControlServer();
    ControlServer(const ControlServer&) = delete;
    ControlServer& operator=(const ControlServer&) = delete;

    int descriptor() const {
        return fd;
    }

    void service(const std::function<std::string(const std::string&)>& handler);
};

std::string request(const std::string& cmd);
bool valid_output_name(const std::string&);
std::string field(const std::string&);
} // namespace rs
