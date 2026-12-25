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
    float tailCushion = 0.0f;
    float startSpan = 0.0f;

    void Snap(float v) {
        value = v;
        target = v;
        velocity = 0.0f;
        startSpan = 0.0f;
    }

    void SetTarget(float newTarget, float newResponse, float newDamping) {
        const float delta = std::fabs(newTarget - value);
        if (std::fabs(newTarget - target) > epsilon || startSpan <= 0.0f) {
            startSpan = std::max(delta, epsilon * 50.0f);
        }
        target = newTarget;
        response = std::max(newResponse, 0.02f);
        damping = std::max(newDamping, 0.05f);
    }

    void TrackTarget(float liveTarget, float trackResponse, float trackDamping) {
        target = liveTarget;
        response = std::max(trackResponse, 0.02f);
        damping = std::max(trackDamping, 0.05f);
        startSpan = 0.0f;
    }

    bool IsSettled() const {
        return std::fabs(value - target) < epsilon && std::fabs(velocity) < (epsilon * 6.0f);
    }

    void Step(float dt) {
        if (IsSettled()) {
            value = target;
            velocity = 0.0f;
            return;
        }

        constexpr float kPi = 3.14159265358979323846f;
        constexpr float kSubstep = 1.0f / 240.0f;
        const float span = std::max(startSpan, epsilon * 50.0f);

        float remaining = std::clamp(dt, 0.0f, 1.0f / 30.0f);
        while (remaining > 0.0f) {
            const float h = std::min(remaining, kSubstep);
            float effResponse = response;
            float effDamping = damping;
            if (tailCushion > 0.0f && startSpan > 0.0f && (target - value) * velocity >= 0.0f) {
                const float rem = std::clamp(std::fabs(target - value) / span, 0.0f, 1.0f);
                if (rem < 0.18f) {
                    const float t = rem / 0.18f;
                    const float cushion = tailCushion * (1.0f - t * t * (3.0f - 2.0f * t));
                    effResponse = response * (1.0f + 0.16f * cushion);
                    effDamping = damping + 0.07f * cushion;
                }
            }
            const float omega = (2.0f * kPi) / effResponse;
            const float k = omega * omega;
            const float c = 2.0f * effDamping * omega;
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
