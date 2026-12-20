#pragma once

#include <algorithm>
#include <cmath>

namespace yland {

struct Spring {
    float value = 0.0f;
    float velocity = 0.0f;
    float target = 0.0f;
    float response = 0.42f;
    float damping = 0.72f;
    float epsilon = 0.01f;

    void Snap(float v) {
        value = v;
        target = v;
        velocity = 0.0f;
    }

    void SetTarget(float newTarget, float newResponse, float newDamping) {
        target = newTarget;
        response = std::max(newResponse, 0.02f);
        damping = std::max(newDamping, 0.05f);
    }

    bool IsSettled() const {
        return std::fabs(value - target) < epsilon && std::fabs(velocity) < epsilon;
    }

    void Step(float dt) {
        if (IsSettled()) {
            value = target;
            velocity = 0.0f;
            return;
        }

        constexpr float kPi = 3.14159265358979323846f;
        constexpr float kSubstep = 1.0f / 240.0f;

        const float omega = (2.0f * kPi) / response;
        const float k = omega * omega;
        const float c = 2.0f * damping * omega; // = 4 * pi * damping / response

        float remaining = std::clamp(dt, 0.0f, 1.0f / 30.0f);
        while (remaining > 0.0f) {
            const float h = std::min(remaining, kSubstep);
            const float force = -k * (value - target) - c * velocity;
            velocity += force * h;
            value += velocity * h;
            remaining -= h;
        }

        if (IsSettled()) {
            value = target;
            velocity = 0.0f;
        }
    }
};

} // namespace yland
