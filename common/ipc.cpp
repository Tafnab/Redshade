#include "ipc.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace rs {
namespace {
struct FD {
    int n;

    ~FD() {
        if (n >= 0) {
            close(n);
        }
    }
};

[[noreturn]] void fail(const char* what) {
    throw std::runtime_error(std::string(what) + ": " + strerror(errno));
}

struct Address {
    sockaddr_un a {};
    socklen_t length;
};

Address address() {
    const char* d = getenv("DISPLAY");
    if (!d || !*d) {
        throw std::runtime_error("DISPLAY is not set");
    }
    std::string display(d);
    if (display.size() > 256) {
        throw std::runtime_error("DISPLAY too long");
    }
    // X screens share one X server. Local aliases unix:0 and :0 are equivalent.
    if (display.rfind("unix:", 0) == 0) {
        display.erase(0, 4);
    }
    if (display.rfind("unix/:", 0) == 0) {
        display.erase(0, 5);
    }
    auto colon = display.rfind(':');
    if (colon != display.npos) {
        auto dot = display.find('.', colon);
        if (dot != display.npos) {
            display.resize(dot);
        }
    }
    // Fixed-length stable FNV-1a name; no filesystem paths or PID files.
    unsigned long long hash = 14695981039346656037ULL;
    for (unsigned char c : display) {
        hash ^= c;
        hash *= 1099511628211ULL;
    }
    std::string name = "redshade.v1." + std::to_string(geteuid()) + "." + std::to_string(hash);
    Address out {};
    out.a.sun_family = AF_UNIX;
    if (name.size() + 1 > sizeof(out.a.sun_path)) {
        throw std::runtime_error("control address too long");
    }
    std::memcpy(out.a.sun_path + 1, name.data(), name.size());
    out.length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + name.size());
    return out;
}

// Abstract sockets have no filesystem permissions. Verify the kernel-supplied
// UID at both ends before interpreting any data from the other process.
void peer(int fd) {
    ucred c {};
    socklen_t len = sizeof(c);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &c, &len) != 0 || len != sizeof(c) ||
        c.uid != geteuid()) {
        throw std::runtime_error("control peer UID mismatch");
    }
}

void timeout(int fd) {
    timeval t { 1, 0 };
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof(t)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof(t))) {
        fail("socket timeout");
    }
}

void send_packet(int fd, const std::string& s) {
    if (s.empty() || s.size() > reply_limit) {
        throw std::runtime_error("invalid packet size");
    }
    ssize_t n = send(fd, s.data(), s.size(), MSG_NOSIGNAL);
    if (n < 0 || static_cast<std::size_t>(n) != s.size()) {
        fail("control send");
    }
}

// MSG_TRUNC reports the original packet length even when our buffer is
// shorter. A truncated command is never interpreted as a valid prefix.
std::string receive(int fd, std::size_t limit) {
    std::string s(limit, '\0');
    ssize_t n = recv(fd, s.data(), s.size(), MSG_TRUNC);
    if (n <= 0) {
        fail("control receive");
    }
    if (static_cast<std::size_t>(n) > limit) {
        throw std::runtime_error("control packet too large");
    }
    s.resize(static_cast<std::size_t>(n));
    return s;
}
} // namespace

bool valid_output_name(const std::string& s) {
    return !s.empty() && s.size() <= 128 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_' || c == '.' || c == ':';
    });
}

std::string field(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (out.size() >= 2048) {
            break;
        }
        out += (c >= 32 && c <= 126) ? static_cast<char>(c) : '?';
    }
    return out;
}

ControlServer::ControlServer() {
    FD s { socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0) };
    if (s.n < 0) {
        fail("control socket");
    }
    auto a = address();
    if (bind(s.n, reinterpret_cast<sockaddr*>(&a.a), a.length) < 0) {
        fail("control bind (another engine may already be running)");
    }
    if (listen(s.n, 8) < 0) {
        fail("control listen");
    }
    fd = s.n;
    s.n = -1;
}

ControlServer::~ControlServer() {
    if (fd >= 0) {
        close(fd);
    }
}

void ControlServer::service(const std::function<std::string(const std::string&)>& handler) {
    // One bounded request per iteration; do not allow idle clients to stall the engine.
    FD c { accept4(fd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK) };
    if (c.n < 0) {
        return;
    }
    try {
        peer(c.n);
        pollfd p { c.n, POLLIN, 0 };
        if (poll(&p, 1, 50) <= 0 || !(p.revents & POLLIN)) {
            return;
        }
        auto cmd = receive(c.n, request_limit);
        std::string result;
        try {
            if (!std::all_of(cmd.begin(), cmd.end(), [](unsigned char v) {
                    return v >= 32 && v <= 126;
                })) {
                throw std::runtime_error("invalid control characters");
            }
            result = handler(cmd);
        } catch (const std::exception& e) {
            result = "ERR\t" + field(e.what()) + "\n";
        }
        if (result.size() > reply_limit) {
            result = "ERR\tstatus exceeds size limit\n";
        }
        send_packet(c.n, result);
    } catch (
        const std::exception&) { /* client disconnected, oversized packet or unauthorized peer */
    }
}

std::string request(const std::string& cmd) {
    if (getuid() != geteuid() || getgid() != getegid() || geteuid() == 0) {
        throw std::runtime_error("control client must run unprivileged");
    }
    if (cmd.empty() || cmd.size() > request_limit) {
        throw std::runtime_error("invalid control request");
    }
    FD s { socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0) };
    if (s.n < 0) {
        fail("control socket");
    }
    timeout(s.n);
    auto a = address();
    if (connect(s.n, reinterpret_cast<sockaddr*>(&a.a), a.length) < 0) {
        if (errno == ECONNREFUSED || errno == ENOENT) {
            throw Offline();
        }
        fail("cannot connect to Redshade engine");
    }
    peer(s.n);
    send_packet(s.n, cmd);
    return receive(s.n, reply_limit);
}
} // namespace rs
