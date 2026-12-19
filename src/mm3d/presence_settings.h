// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <mutex>
#include <optional>

namespace MM3D::PresenceSettings {
struct Values {
    // enabled, location, cycle, statistics, session
    std::array<bool, 5> flags{false, true, true, true, true};
    std::array<char, 21> application_id{};
};
inline std::mutex mutex;
inline Values current;
inline std::optional<Values> pending;
inline Values Get() {
    std::lock_guard lock(mutex);
    return pending.value_or(current);
}
inline void Request(const Values& value) {
    std::lock_guard lock(mutex);
    pending = value;
}
inline std::optional<Values> Take() {
    std::lock_guard lock(mutex);
    auto value = pending;
    pending.reset();
    return value;
}
inline void Publish(const Values& value) {
    std::lock_guard lock(mutex);
    current = value;
}
} // namespace MM3D::PresenceSettings
