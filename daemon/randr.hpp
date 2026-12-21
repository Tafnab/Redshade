#pragma once
#include "core.hpp"
#include <memory>

namespace rs {
struct OutputStatus {
    std::string name;
    unsigned long crtc;
    std::string state;
};

class Randr {
    struct Impl;
    std::unique_ptr<Impl> p;

public:
    Randr();
    ~Randr();
    Randr(const Randr&) = delete;
    Randr& operator=(const Randr&) = delete;
    void list();
    std::vector<OutputStatus> outputs();
    void validate(const Config&);
    void update(const Config&, bool enabled, bool transition);
    void restore() noexcept;
};
} // namespace rs
