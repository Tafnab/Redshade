#pragma once
#include <linux/capability.h>
#include <stdexcept>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace rs {
// All three programs work as the desktop user. Check capability sets as
// well as UIDs, then prevent exec from increasing this process's privileges.
inline void unprivileged() {
    if (getuid() == 0 || geteuid() == 0 || getuid() != geteuid() || getgid() != getegid()) {
        throw std::runtime_error(
            "refusing root/setuid/setgid execution; use your X11 session account");
    }
    struct __user_cap_header_struct header { _LINUX_CAPABILITY_VERSION_3, 0 };
    struct __user_cap_data_struct caps[2] {};
    if (syscall(SYS_capget, &header, caps) != 0) {
        throw std::runtime_error("cannot verify Linux capabilities");
    }
    for (const auto& cap : caps) {
        if (cap.effective || cap.permitted || cap.inheritable) {
            throw std::runtime_error("refusing execution with Linux capabilities");
        }
    }
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        throw std::runtime_error("cannot enable no_new_privs");
    }
}
} // namespace rs
