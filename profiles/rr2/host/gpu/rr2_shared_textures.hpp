#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace mhp3rd::gpu::rr2_shared {

struct TextureImage {
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t generation{};
    std::vector<std::uint32_t> rgba;
};

struct Store {
    std::mutex mutex;
    TextureImage road;
    TextureImage sky;
    std::uint64_t road_key{};
    std::uint64_t sky_key{};
    std::atomic<std::uint32_t> road_gen{0u};
    std::atomic<std::uint32_t> sky_gen{0u};
};

inline Store &store() {
    static Store s;
    return s;
}

inline void publish_road(std::uint64_t key, std::uint32_t width, std::uint32_t height,
    const std::uint32_t *pixels) {
    if (pixels == nullptr || width < 32u || height < 32u) return;
    Store &s = store();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.road_key == key && !s.road.rgba.empty()) return;
    s.road_key = key;
    s.road.width = width;
    s.road.height = height;
    s.road.rgba.assign(pixels, pixels + static_cast<std::size_t>(width) * height);
    s.road.generation = s.road_gen.fetch_add(1u, std::memory_order_relaxed) + 1u;
}

inline void publish_sky(std::uint64_t key, std::uint32_t width, std::uint32_t height,
    const std::uint32_t *pixels) {
    if (pixels == nullptr || width < 32u || height < 32u) return;
    Store &s = store();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.sky_key == key && !s.sky.rgba.empty()) return;
    s.sky_key = key;
    s.sky.width = width;
    s.sky.height = height;
    s.sky.rgba.assign(pixels, pixels + static_cast<std::size_t>(width) * height);
    s.sky.generation = s.sky_gen.fetch_add(1u, std::memory_order_relaxed) + 1u;
}

inline bool copy_road(TextureImage &out) {
    Store &s = store();
    if (s.road_gen.load(std::memory_order_relaxed) == out.generation && !out.rgba.empty()) return false;
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.road.rgba.empty()) return false;
    out = s.road;
    return true;
}

inline bool copy_sky(TextureImage &out) {
    Store &s = store();
    if (s.sky_gen.load(std::memory_order_relaxed) == out.generation && !out.rgba.empty()) return false;
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.sky.rgba.empty()) return false;
    out = s.sky;
    return true;
}

} // namespace mhp3rd::gpu::rr2_shared
