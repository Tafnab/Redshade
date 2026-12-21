#pragma once
#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>

namespace rs {
// A temporary suspension is distinct from turning adjustment off indefinitely.
// Use a monotonic clock so corrections to the wall clock cannot end it early.
class Adjustment {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;

    bool enabled() const {
        return active;
    }

    bool suspended() const {
        return deadline.has_value();
    }

    void set_enabled(bool value) {
        deadline.reset();
        active = value;
    }

    void suspend(int minutes, Time now) {
        if (minutes != 30 && minutes != 60 && minutes != 120) {
            throw std::invalid_argument("Choose 30, 60 or 120 minutes.");
        }
        if (!active) {
            throw std::logic_error("Enable adjustment before suspending it.");
        }
        deadline = now + std::chrono::minutes(minutes);
        active = false;
    }

    int remaining(Time now) const {
        if (!deadline || now >= *deadline) {
            return 0;
        }
        return static_cast<int>(std::chrono::ceil<std::chrono::seconds>(*deadline - now).count());
    }

    // Only a live deadline can re-enable adjustment. Disable cancels that deadline.
    bool expire(Time now) {
        if (!deadline || now < *deadline) {
            return false;
        }
        set_enabled(true);
        return true;
    }

private:
    bool active = true;
    std::optional<Time> deadline;
};

inline int duration_minutes(const std::string& value) {
    if (value == "30") {
        return 30;
    }
    if (value == "60") {
        return 60;
    }
    if (value == "120") {
        return 120;
    }
    throw std::invalid_argument("Choose 30, 60 or 120 minutes.");
}
} // namespace rs
