// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace MM3D::GyroFilter {

constexpr float kRadToDeg = 180.0f / 3.14159265358979323846f;
constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;

constexpr float DeadzonePercentToDps(int percent) noexcept {
    // 0% -> 0.0 deg/s, 10% (default) -> 2.0 deg/s, 50% -> 10.0 deg/s.
    return static_cast<float>(std::clamp(percent, 0, 50)) * 0.2f;
}

constexpr int DpsToDeadzonePercent(float dps) noexcept {
    return std::clamp(static_cast<int>(std::lround(dps * 5.0f)), 0, 50);
}

struct Config {
    float sensitivity_x{1.0f}; // Horizontal (yaw / roll)
    float sensitivity_y{1.0f}; // Vertical (pitch)
    float deadzone_dps{2.0f};  // Radial deadzone in deg/s (default 10% = 2.0 deg/s)
    bool invert_x{false};
    bool invert_y{false};
    bool auto_zero{true};      // Adaptive stillness drift zeroing
};

enum class CalibrationState : std::uint8_t {
    Idle = 0,
    Running = 1,
    Succeeded = 2,
    FailedMoved = 3,
};

// Shared gyro drift-compensation, radial deadzone, and per-axis scaling filter.
// Operates in 3DS HID gyro coordinates (deg/s): x = vertical pitch, y/z = horizontal yaw/roll.
class Conditioner {
public:
    void SetManualBias(std::array<float, 3> bias_dps) {
        std::scoped_lock lock{mutex};
        manual_bias = bias_dps;
        auto_bias = {0.0f, 0.0f, 0.0f};
        still_time = 0.0f;
    }

    std::array<float, 3> ManualBias() const {
        std::scoped_lock lock{mutex};
        return manual_bias;
    }

    void ResetAutoBias() {
        std::scoped_lock lock{mutex};
        auto_bias = {0.0f, 0.0f, 0.0f};
        rest_ref = {0.0f, 0.0f, 0.0f};
        still_time = 0.0f;
        has_rest_ref = false;
    }

    void RequestCalibration() {
        std::scoped_lock lock{mutex};
        calibrating = true;
        calib_state = CalibrationState::Running;
        calib_sum = {0.0f, 0.0f, 0.0f};
        calib_ref = {0.0f, 0.0f, 0.0f};
        calib_has_ref = false;
        calib_samples = 0;
        calib_still_time = 0.0f;
        calib_total_time = 0.0f;
    }

    CalibrationState GetCalibrationState() const {
        std::scoped_lock lock{mutex};
        return calib_state;
    }

    // Condition raw angular velocity in deg/s (3DS axis frame: x=pitch, y/z=horizontal).
    std::array<float, 3> Process(std::array<float, 3> raw_dps, const Config& cfg, float dt_s) {
        for (float v : raw_dps) {
            if (!std::isfinite(v)) {
                return {0.0f, 0.0f, 0.0f};
            }
        }
        const float dt = std::clamp(dt_s, 0.001f, 0.1f);
        const float raw_mag = Magnitude(raw_dps);

        std::array<float, 3> bias{};
        {
            std::scoped_lock lock{mutex};

            if (calibrating) {
                calib_total_time += dt;
                if (!calib_has_ref) {
                    calib_ref = raw_dps;
                    calib_has_ref = true;
                }
                const float move_mag = Distance(raw_dps, calib_ref);
                if (raw_mag < 15.0f && move_mag < 3.0f) {
                    for (std::size_t i = 0; i < 3; ++i) {
                        calib_sum[i] += raw_dps[i];
                    }
                    ++calib_samples;
                    calib_still_time += dt;
                } else {
                    calib_sum = {0.0f, 0.0f, 0.0f};
                    calib_ref = raw_dps;
                    calib_samples = 0;
                    calib_still_time = 0.0f;
                }

                if (calib_still_time >= 0.8f && calib_samples >= 20) {
                    const float inv = 1.0f / static_cast<float>(calib_samples);
                    for (std::size_t i = 0; i < 3; ++i) {
                        manual_bias[i] = std::clamp(calib_sum[i] * inv, -15.0f, 15.0f);
                    }
                    auto_bias = {0.0f, 0.0f, 0.0f};
                    still_time = 0.0f;
                    calibrating = false;
                    calib_state = CalibrationState::Succeeded;
                } else if (calib_total_time >= 3.0f) {
                    calibrating = false;
                    calib_state = CalibrationState::FailedMoved;
                }
                return {0.0f, 0.0f, 0.0f};
            }

            if (cfg.auto_zero) {
                if (!has_rest_ref) {
                    rest_ref = raw_dps;
                    has_rest_ref = true;
                }
                const float delta_mag = Distance(raw_dps, rest_ref);
                if (raw_mag < 15.0f && delta_mag < 2.2f) {
                    still_time += dt;
                    if (still_time >= 0.5f) {
                        const float alpha = std::clamp(dt * 1.5f, 0.005f, 0.15f);
                        for (std::size_t i = 0; i < 3; ++i) {
                            const float target = raw_dps[i] - manual_bias[i];
                            auto_bias[i] += (target - auto_bias[i]) * alpha;
                            const float total = manual_bias[i] + auto_bias[i];
                            if (total > 12.0f) {
                                auto_bias[i] = 12.0f - manual_bias[i];
                            } else if (total < -12.0f) {
                                auto_bias[i] = -12.0f - manual_bias[i];
                            }
                        }
                    }
                } else {
                    still_time = 0.0f;
                    rest_ref = raw_dps;
                }
            } else {
                still_time = 0.0f;
            }

            for (std::size_t i = 0; i < 3; ++i) {
                bias[i] = manual_bias[i] + (cfg.auto_zero ? auto_bias[i] : 0.0f);
            }
        }

        std::array<float, 3> u{
            raw_dps[0] - bias[0],
            raw_dps[1] - bias[1],
            raw_dps[2] - bias[2],
        };

        const float dz = std::clamp(cfg.deadzone_dps, 0.0f, 15.0f);
        const float mag = Magnitude(u);
        if (mag <= dz || mag <= 1e-6f) {
            return {0.0f, 0.0f, 0.0f};
        }
        if (dz > 0.0f) {
            const float scale = (mag - dz) / mag;
            u[0] *= scale;
            u[1] *= scale;
            u[2] *= scale;
        }

        const float sx = std::clamp(cfg.sensitivity_x, 0.25f, 4.0f) * (cfg.invert_x ? -1.0f : 1.0f);
        const float sy = std::clamp(cfg.sensitivity_y, 0.25f, 4.0f) * (cfg.invert_y ? -1.0f : 1.0f);
        return {u[0] * sy, u[1] * sx, u[2] * sx};
    }

private:
    static float Magnitude(const std::array<float, 3>& v) noexcept {
        return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    }
    static float Distance(const std::array<float, 3>& a, const std::array<float, 3>& b) noexcept {
        const float dx = a[0] - b[0];
        const float dy = a[1] - b[1];
        const float dz = a[2] - b[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    mutable std::mutex mutex;
    std::array<float, 3> manual_bias{0.0f, 0.0f, 0.0f};
    std::array<float, 3> auto_bias{0.0f, 0.0f, 0.0f};
    std::array<float, 3> rest_ref{0.0f, 0.0f, 0.0f};
    bool has_rest_ref{false};
    float still_time{0.0f};

    bool calibrating{false};
    CalibrationState calib_state{CalibrationState::Idle};
    std::array<float, 3> calib_sum{0.0f, 0.0f, 0.0f};
    std::array<float, 3> calib_ref{0.0f, 0.0f, 0.0f};
    bool calib_has_ref{false};
    std::uint32_t calib_samples{0};
    float calib_still_time{0.0f};
    float calib_total_time{0.0f};
};

} // namespace MM3D::GyroFilter
