#pragma once

#include <algorithm>
#include <cmath>

namespace litedock {

struct SpringValue {
    float value = 0.0f;
    float velocity = 0.0f;
    float target = 0.0f;
    float stiffness = 360.0f;
    float damping = 26.0f;

    bool IsSettled(float epsilon = 0.002f) const noexcept {
        return std::fabs(target - value) <= epsilon && std::fabs(velocity) <= epsilon * 10.0f;
    }

    void Snap(float v) noexcept {
        value = v;
        target = v;
        velocity = 0.0f;
    }

    // Returns true if still moving.
    bool Step(float dt) noexcept {
        dt = std::clamp(dt, 0.001f, 0.05f);
        // Sub-step once for stiff springs so 60Hz remains unconditionally stable
        const int steps = (dt > 0.018f) ? 2 : 1;
        const float subDt = dt / static_cast<float>(steps);
        for (int i = 0; i < steps; ++i) {
            const float force = stiffness * (target - value) - damping * velocity;
            velocity += force * subDt;
            value += velocity * subDt;
        }
        if (IsSettled()) {
            value = target;
            velocity = 0.0f;
            return false;
        }
        return true;
    }
};

inline float ExpSmooth(float current, float target, float speed, float dt) noexcept {
    dt = std::clamp(dt, 0.001f, 0.05f);
    const float alpha = 1.0f - std::exp(-speed * dt);
    const float next = current + (target - current) * alpha;
    return (std::fabs(target - next) < 0.001f) ? target : next;
}

// Upward spring bounce (negative Y offset in DIP) when launching an app.
struct LaunchBounce {
    float offsetY = 0.0f;
    float velocityY = 0.0f;
    int bouncesRemaining = 0;
    float gravity = 2400.0f;

    void Trigger(int cycles = 2) noexcept {
        bouncesRemaining = std::max(1, cycles);
        offsetY = 0.0f;
        velocityY = -360.0f;
    }

    bool IsActive() const noexcept {
        return bouncesRemaining > 0 || offsetY < -0.1f || std::fabs(velocityY) > 1.0f;
    }

    bool Step(float dt) noexcept {
        if (!IsActive()) {
            offsetY = 0.0f;
            velocityY = 0.0f;
            bouncesRemaining = 0;
            return false;
        }
        dt = std::clamp(dt, 0.001f, 0.033f);
        velocityY += gravity * dt;
        offsetY += velocityY * dt;
        if (offsetY >= 0.0f) {
            offsetY = 0.0f;
            if (bouncesRemaining > 1) {
                --bouncesRemaining;
                velocityY = -std::fabs(velocityY) * 0.62f;
            } else {
                bouncesRemaining = 0;
                velocityY = 0.0f;
                return false;
            }
        }
        return true;
    }
};

}  // namespace litedock
