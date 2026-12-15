#pragma once

#include "settings/settings.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace mhp3rd::weather {

struct State {
    float rain_rate{};       // 0..1 falling rain streak intensity
    float road_wetness{};    // 0..1 asphalt puddles, reflections, and slip physics (lags rain so puddles dry slowly)
    float cloud_cover{};     // 0..1 overcast sky & mist density
    float lightning_flash{}; // 0..1 brief distant storm flash during heavy downpours
    const char *label{"Clear"};
};

inline float smoothstep01(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// Evaluates the live weather state for both static modes (Off/Light/Heavy) and
// the continuous Dynamic weather cycle (Light Rain -> Heavy Storm -> Clearing
// Puddles -> Sunny -> Gathering Clouds -> Light Rain).
inline State evaluate(settings::RainMode mode, bool in_race) {
    if (!in_race || mode == settings::RainMode::Off) return {};
    if (mode == settings::RainMode::Light) return {0.55f, 0.58f, 0.55f, 0.0f, "Light Rain"};
    if (mode == settings::RainMode::Heavy) return {1.0f, 1.0f, 1.0f, 0.0f, "Heavy Rain"};

    using Clock = std::chrono::steady_clock;
    static const Clock::time_point start = Clock::now();
    const float elapsed = std::chrono::duration<float>(Clock::now() - start).count();
    constexpr float kCycleSeconds = 150.0f;
    const float t = std::fmod(elapsed, kCycleSeconds);

    State out{};
    if (t < 24.0f) {
        // Light shower with wet glistening asphalt.
        out.rain_rate = 0.48f;
        out.road_wetness = 0.58f;
        out.cloud_cover = 0.52f;
        out.label = "Light Rain";
    } else if (t < 56.0f) {
        // Building into a heavy storm with deep puddles & occasional distant lightning.
        const float u = smoothstep01((t - 24.0f) / 18.0f);
        out.rain_rate = 0.48f + 0.52f * u;
        out.road_wetness = 0.58f + 0.42f * u;
        out.cloud_cover = 0.52f + 0.48f * u;
        out.label = u > 0.65f ? "Heavy Storm" : "Rain";
        if (u > 0.7f) {
            const float bolt_phase = std::fmod(elapsed * 0.23f, 1.0f);
            if (bolt_phase > 0.965f) {
                const float f = (bolt_phase - 0.965f) / 0.035f;
                out.lightning_flash = std::sin(f * 3.1415926f) * 0.42f;
            }
        }
    } else if (t < 82.0f) {
        // Rain tapers off while road puddles linger brightly.
        const float u = smoothstep01((t - 56.0f) / 26.0f);
        out.rain_rate = 1.0f - u;
        out.road_wetness = 1.0f - 0.26f * u;
        out.cloud_cover = 1.0f - 0.52f * u;
        out.label = u > 0.6f ? "Clearing" : "Light Rain";
    } else if (t < 112.0f) {
        // Sun breaks through onto evaporating mirror puddles.
        const float u = smoothstep01((t - 82.0f) / 30.0f);
        out.rain_rate = 0.0f;
        out.road_wetness = 0.74f * (1.0f - u);
        out.cloud_cover = 0.48f * (1.0f - u);
        out.label = u > 0.55f ? "Sunny" : "Drying Road";
    } else if (t < 134.0f) {
        // Crisp clear sunny racing.
        out.rain_rate = 0.0f;
        out.road_wetness = 0.0f;
        out.cloud_cover = 0.0f;
        out.label = "Clear";
    } else {
        // Clouds roll back in and drizzle begins.
        const float u = smoothstep01((t - 134.0f) / 16.0f);
        out.rain_rate = 0.48f * u;
        out.road_wetness = 0.58f * u;
        out.cloud_cover = 0.52f * u;
        out.label = u > 0.45f ? "Drizzle" : "Overcast";
    }
    return out;
}

} // namespace mhp3rd::weather
