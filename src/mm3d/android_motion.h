// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <tuple>

#include "common/vector_math.h"
#include "mm3d/gyro_filter.h"

namespace MM3D::AndroidMotion {

enum Source : int {
    Off = 0,
    Auto = 1,       // Prefer connected Bluetooth/USB controller gyro, fall back to device IMU
    Device = 2,     // Built-in handheld / phone IMU only
    Controller = 3, // External Bluetooth/USB controller gyro only (works handheld or docked)
};

inline std::atomic<int> source{Auto};
inline std::atomic<float> sensitivity_x{1.0f};
inline std::atomic<float> sensitivity_y{1.0f};
inline std::atomic<float> deadzone_dps{2.0f};
inline std::atomic<bool> invert_x{false};
inline std::atomic<bool> invert_y{false};
inline std::atomic<bool> auto_zero{true};

inline std::atomic<bool> controller_active{false};

namespace Detail {

constexpr float kStandardGravity = 9.80665f;
constexpr Common::Vec3<float> kNeutralAccel{0.0f, -1.0f, 0.0f};
constexpr Common::Vec3<float> kZeroGyro{0.0f, 0.0f, 0.0f};

struct State {
    std::mutex mutex;
    std::array<GyroFilter::Conditioner, 2> conditioners{}; // [0] = device, [1] = controller
    std::array<std::chrono::steady_clock::time_point, 2> last_sample{};
    std::array<bool, 2> has_last_sample{false, false};
    Common::Vec3<float> device_gyro_out{0.0f, 0.0f, 0.0f};
    Common::Vec3<float> controller_accel{0.0f, -1.0f, 0.0f};
    Common::Vec3<float> controller_gyro_out{0.0f, 0.0f, 0.0f};
};

inline State& GetState() {
    static State state;
    return state;
}

inline GyroFilter::Config CurrentConfig() {
    return GyroFilter::Config{
        .sensitivity_x = sensitivity_x.load(std::memory_order_relaxed),
        .sensitivity_y = sensitivity_y.load(std::memory_order_relaxed),
        .deadzone_dps = deadzone_dps.load(std::memory_order_relaxed),
        .invert_x = invert_x.load(std::memory_order_relaxed),
        .invert_y = invert_y.load(std::memory_order_relaxed),
        .auto_zero = auto_zero.load(std::memory_order_relaxed),
    };
}

inline float SampleDt(State& state, int slot) {
    const auto now = std::chrono::steady_clock::now();
    float dt = 0.01f;
    if (state.has_last_sample[slot]) {
        dt = std::chrono::duration<float>(now - state.last_sample[slot]).count();
        dt = std::clamp(dt, 0.001f, 0.1f);
    }
    state.last_sample[slot] = now;
    state.has_last_sample[slot] = true;
    return dt;
}

} // namespace Detail

inline void ApplyConfig(int source_val, float sens_x, float sens_y, int deadzone_percent,
                        bool inv_x, bool inv_y, bool enable_auto_zero) {
    const int clamped_source = std::clamp(source_val, int(Off), int(Controller));
    sensitivity_x.store(std::clamp(sens_x, 0.25f, 4.0f), std::memory_order_relaxed);
    sensitivity_y.store(std::clamp(sens_y, 0.25f, 4.0f), std::memory_order_relaxed);
    deadzone_dps.store(GyroFilter::DeadzonePercentToDps(deadzone_percent),
                       std::memory_order_relaxed);
    invert_x.store(inv_x, std::memory_order_relaxed);
    invert_y.store(inv_y, std::memory_order_relaxed);
    auto_zero.store(enable_auto_zero, std::memory_order_relaxed);

    auto& state = Detail::GetState();
    const int prev = source.exchange(clamped_source, std::memory_order_relaxed);
    std::scoped_lock lock{state.mutex};
    if (prev != clamped_source) {
        state.conditioners[0].ResetAutoBias();
        state.conditioners[1].ResetAutoBias();
        state.has_last_sample = {false, false};
    }
    state.device_gyro_out = Detail::kZeroGyro;
    state.controller_gyro_out = Detail::kZeroGyro;
}

// slot: 0 = built-in device IMU, 1 = external Bluetooth/USB controller.
// bias_dps is already in 3DS HID gyro coordinates (deg/s).
inline void SetManualBias(int slot, float bx_dps, float by_dps, float bz_dps) {
    if (slot < 0 || slot > 1) {
        return;
    }
    auto& state = Detail::GetState();
    std::scoped_lock lock{state.mutex};
    state.conditioners[slot].SetManualBias({
        std::clamp(bx_dps, -25.0f, 25.0f),
        std::clamp(by_dps, -25.0f, 25.0f),
        std::clamp(bz_dps, -25.0f, 25.0f),
    });
}

inline void SetControllerActive(bool active) {
    controller_active.store(active, std::memory_order_relaxed);
    auto& state = Detail::GetState();
    std::scoped_lock lock{state.mutex};
    state.conditioners[1].ResetAutoBias();
    state.has_last_sample[1] = false;
    state.controller_accel = Detail::kNeutralAccel;
    state.controller_gyro_out = Detail::kZeroGyro;
}

// Feed raw built-in device gyro sample already transformed into 3DS HID coordinates (deg/s).
inline void PushDeviceGyroDps(Common::Vec3<float> raw_dps) {
    auto& state = Detail::GetState();
    const auto cfg = Detail::CurrentConfig();
    std::scoped_lock lock{state.mutex};
    const float dt = Detail::SampleDt(state, 0);
    const auto out = state.conditioners[0].Process({raw_dps.x, raw_dps.y, raw_dps.z}, cfg, dt);
    state.device_gyro_out = {out[0], out[1], out[2]};
}

// Feed raw Bluetooth/USB controller accelerometer in m/s^2 (Android HID gamepad frame: +X right,
// +Y up, +Z toward player). Converts to 3DS HID g units matching SDL controller mapping.
inline void PushControllerAccel(float ax_mps2, float ay_mps2, float az_mps2) {
    if (!std::isfinite(ax_mps2) || !std::isfinite(ay_mps2) || !std::isfinite(az_mps2)) {
        return;
    }
    auto& state = Detail::GetState();
    std::scoped_lock lock{state.mutex};
    state.controller_accel = {
        ax_mps2 / Detail::kStandardGravity,
        -ay_mps2 / Detail::kStandardGravity,
        az_mps2 / Detail::kStandardGravity,
    };
}

// Feed raw Bluetooth/USB controller gyro in rad/s (Android HID gamepad frame: +X right, +Y up,
// +Z toward player). Converts to 3DS HID deg/s matching SDL controller mapping and applies filter.
inline void PushControllerGyroRad(float gx_rad, float gy_rad, float gz_rad) {
    if (!std::isfinite(gx_rad) || !std::isfinite(gy_rad) || !std::isfinite(gz_rad)) {
        return;
    }
    const std::array<float, 3> raw_dps{
        -gx_rad * GyroFilter::kRadToDeg,
        gy_rad * GyroFilter::kRadToDeg,
        -gz_rad * GyroFilter::kRadToDeg,
    };
    auto& state = Detail::GetState();
    const auto cfg = Detail::CurrentConfig();
    std::scoped_lock lock{state.mutex};
    const float dt = Detail::SampleDt(state, 1);
    const auto out = state.conditioners[1].Process(raw_dps, cfg, dt);
    state.controller_gyro_out = {out[0], out[1], out[2]};
}

// Returns the active {accel (g), gyro (deg/s)} pair for NDKMotion::GetStatus().
inline std::tuple<Common::Vec3<float>, Common::Vec3<float>>
SelectStatus(Common::Vec3<float> device_accel) {
    const int mode = source.load(std::memory_order_relaxed);
    if (mode == Off) {
        return {Detail::kNeutralAccel, Detail::kZeroGyro};
    }
    const bool has_controller = controller_active.load(std::memory_order_relaxed);
    const bool use_controller = (mode == Controller) || (mode == Auto && has_controller);
    auto& state = Detail::GetState();
    std::scoped_lock lock{state.mutex};
    if (use_controller) {
        if (!has_controller) {
            return {Detail::kNeutralAccel, Detail::kZeroGyro};
        }
        return {state.controller_accel, state.controller_gyro_out};
    }
    const bool has_dev_accel =
        (device_accel.x * device_accel.x + device_accel.y * device_accel.y +
         device_accel.z * device_accel.z) > 0.01f;
    return {has_dev_accel ? device_accel : Detail::kNeutralAccel, state.device_gyro_out};
}

} // namespace MM3D::AndroidMotion
