#pragma once

// Bonus Minigame: Ridge Racer 2 — CRASH HAVOC Mode
// Burnout-inspired oncoming traffic dodge & slow-motion 3D ragdoll crash mode
// styled after Ridge Racer 2, reusing the base game's live road & skybox textures
// and letting you pick your Ridge Racer machine before starting.
// Launch from Esc -> Crash Havoc tab, Esc -> Video, or press F7 anytime.

#include "gpu/rr2_shared_textures.hpp"

#include "imgui.h"
#include "imgui_internal.h"
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace mhp3rd::ui::crash_havoc {
namespace detail {

struct Vec3 {
    float x{}, y{}, z{};
    Vec3 operator+(const Vec3 &o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3 &o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};

inline Vec3 rotate_euler(const Vec3 &v, float pitch, float yaw, float roll) {
    const float cr = std::cos(roll), sr = std::sin(roll);
    Vec3 a{v.x * cr - v.y * sr, v.x * sr + v.y * cr, v.z};
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    Vec3 b{a.x, a.y * cp - a.z * sp, a.y * sp + a.z * cp};
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    return {b.x * cy + b.z * sy, b.y, -b.x * sy + b.z * cy};
}

struct Camera {
    Vec3 pos{};
    float yaw{};
    float pitch{};
    float roll{};
    float focal{1.0f};
    float cx{}, cy{}, w{}, h{};
};

inline bool project(const Camera &cam, const Vec3 &world, ImVec2 &out, float *out_z = nullptr) {
    Vec3 d = world - cam.pos;
    const float cy = std::cos(-cam.yaw), sy = std::sin(-cam.yaw);
    Vec3 r1{d.x * cy + d.z * sy, d.y, -d.x * sy + d.z * cy};
    const float cp = std::cos(cam.pitch), sp = std::sin(cam.pitch);
    Vec3 r2{r1.x, r1.y * cp - r1.z * sp, r1.y * sp + r1.z * cp};
    const float cr = std::cos(-cam.roll), sr = std::sin(-cam.roll);
    Vec3 r3{r2.x * cr - r2.y * sr, r2.x * sr + r2.y * cr, r2.z};
    if (r3.z <= 0.45f) return false;
    const float inv = cam.focal / r3.z;
    out = {cam.cx + r3.x * inv, cam.cy - r3.y * inv};
    if (out_z != nullptr) *out_z = r3.z;
    return true;
}

inline ImU32 shade_col(ImU32 col, float k) {
    const int r = std::clamp(static_cast<int>(((col >> IM_COL32_R_SHIFT) & 0xFFu) * k), 0, 255);
    const int g = std::clamp(static_cast<int>(((col >> IM_COL32_G_SHIFT) & 0xFFu) * k), 0, 255);
    const int b = std::clamp(static_cast<int>(((col >> IM_COL32_B_SHIFT) & 0xFFu) * k), 0, 255);
    const int a = static_cast<int>((col >> IM_COL32_A_SHIFT) & 0xFFu);
    return IM_COL32(r, g, b, a);
}

struct MachineSpec {
    const char *name;
    const char *maker;
    const char *tagline;
    const char *number;
    ImU32 body_col;
    ImU32 stripe_col;
    ImU32 glass_col;
    Vec3 half;
    bool has_wing;
    float max_speed;    // m/s normal
    float nitro_speed;  // m/s boosting
    float steer_rate;   // m/s lateral
    float crash_carry;  // ragdoll momentum multiplier
    float crash_bounce; // vertical launch factor
    int stat_speed;     // 1..10
    int stat_nitro;     // 1..10
    int stat_mass;      // 1..10
    int stat_handling;  // 1..10
};

constexpr std::array<MachineSpec, 6> kMachines{{
    {"FIERA Type-S", "KAMATA", "Balanced Drift All-Rounder", "765",
        IM_COL32(224, 34, 46, 255), IM_COL32(248, 248, 252, 255), IM_COL32(58, 118, 168, 235),
        {1.06f, 0.58f, 2.28f}, true, 78.0f, 112.0f, 18.0f, 0.96f, 1.00f, 8, 8, 7, 8},
    {"CRINALE", "SOLDAT", "Ultra-Fast Carbon Prototype", "13",
        IM_COL32(28, 34, 48, 255), IM_COL32(42, 198, 255, 255), IM_COL32(34, 96, 152, 235),
        {1.12f, 0.50f, 2.48f}, true, 88.0f, 128.0f, 19.5f, 1.02f, 1.05f, 10, 10, 6, 9},
    {"ESPERANZA", "GNADE", "Agile Seaside Cornering Spec", "22",
        IM_COL32(26, 96, 224, 255), IM_COL32(252, 206, 48, 255), IM_COL32(68, 136, 188, 235),
        {1.04f, 0.56f, 2.24f}, true, 76.0f, 110.0f, 21.5f, 0.94f, 0.98f, 7, 8, 6, 10},
    {"BISONTE", "ASSOLUTO", "Heavy Supercar — Huge Wreck Carry", "88",
        IM_COL32(238, 104, 22, 255), IM_COL32(28, 30, 36, 255), IM_COL32(52, 86, 118, 235),
        {1.14f, 0.56f, 2.38f}, true, 82.0f, 118.0f, 16.5f, 1.08f, 1.06f, 9, 9, 9, 7},
    {"HIJACK", "DANVER", "Heavy Muscle Truck — Chain Havoc Beast", "99",
        IM_COL32(238, 188, 26, 255), IM_COL32(24, 26, 30, 255), IM_COL32(46, 74, 98, 235),
        {1.22f, 0.84f, 2.52f}, false, 74.0f, 108.0f, 14.5f, 1.16f, 0.92f, 7, 8, 10, 6},
    {"E.O.", "HIMMEL", "Lightweight Aero — Maximum Air Time", "07",
        IM_COL32(236, 240, 248, 255), IM_COL32(22, 138, 236, 255), IM_COL32(48, 104, 156, 235),
        {1.05f, 0.52f, 2.32f}, true, 81.0f, 116.0f, 20.5f, 1.00f, 1.24f, 8, 9, 5, 9},
}};

inline void draw_box3d(ImDrawList *dl, const Camera &cam, const Vec3 &center, const Vec3 &half, float pitch, float yaw,
    float roll, ImU32 base_col, ImU32 stripe_col, ImU32 glass_col, bool headlights, bool taillights, bool on_fire,
    bool has_wing = false) {
    static constexpr Vec3 kLocal[8] = {
        {-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
        {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1},
    };
    Vec3 wv[8];
    ImVec2 pv[8];
    float pz[8];
    for (int i = 0; i < 8; ++i) {
        Vec3 loc{kLocal[i].x * half.x, kLocal[i].y * half.y, kLocal[i].z * half.z};
        wv[i] = center + rotate_euler(loc, pitch, yaw, roll);
        if (!project(cam, wv[i], pv[i], &pz[i])) return;
    }

    struct Face {
        int idx[4];
        float shade;
        bool is_top;
        bool is_front;
        bool is_back;
        bool is_side;
    };
    static constexpr Face kFaces[6] = {
        {{0, 1, 2, 3}, 0.76f, false, false, true, false},  // -Z (rear)
        {{5, 4, 7, 6}, 0.88f, false, true, false, false},  // +Z (front)
        {{4, 0, 3, 7}, 0.84f, false, false, false, true},  // -X (left)
        {{1, 5, 6, 2}, 0.94f, false, false, false, true},  // +X (right)
        {{3, 2, 6, 7}, 1.14f, true, false, false, false},  // +Y (roof)
        {{4, 5, 1, 0}, 0.42f, false, false, false, false}, // -Y (bottom)
    };
    struct SortFace {
        int f;
        float depth;
    };
    SortFace order[6];
    for (int i = 0; i < 6; ++i) {
        const auto &fc = kFaces[i];
        order[i] = {i, 0.25f * (pz[fc.idx[0]] + pz[fc.idx[1]] + pz[fc.idx[2]] + pz[fc.idx[3]])};
    }
    std::sort(order, order + 6, [](const SortFace &a, const SortFace &b) { return a.depth > b.depth; });

    const auto bilerp = [](const ImVec2 q[4], float u, float v) -> ImVec2 {
        const float x0 = q[0].x + (q[1].x - q[0].x) * u;
        const float y0 = q[0].y + (q[1].y - q[0].y) * u;
        const float x1 = q[3].x + (q[2].x - q[3].x) * u;
        const float y1 = q[3].y + (q[2].y - q[3].y) * u;
        return {x0 + (x1 - x0) * v, y0 + (y1 - y0) * v};
    };

    for (const auto &sf : order) {
        const auto &fc = kFaces[sf.f];
        ImVec2 q[4] = {pv[fc.idx[0]], pv[fc.idx[1]], pv[fc.idx[2]], pv[fc.idx[3]]};
        const float cross = (q[1].x - q[0].x) * (q[2].y - q[0].y) - (q[1].y - q[0].y) * (q[2].x - q[0].x);
        if (cross > 0.0f) continue;
        ImU32 col = shade_col(base_col, on_fire ? fc.shade * 0.50f : fc.shade);
        dl->AddConvexPolyFilled(q, 4, col);
        dl->AddPolyline(q, 4, shade_col(base_col, 0.38f), ImDrawFlags_Closed, 1.25f);

        if (fc.is_top) {
            // Racing center stripe along hood & roof
            if ((stripe_col >> 24u) > 0u) {
                ImVec2 st[4] = {bilerp(q, 0.40f, 0.03f), bilerp(q, 0.60f, 0.03f), bilerp(q, 0.60f, 0.97f),
                    bilerp(q, 0.40f, 0.97f)};
                dl->AddConvexPolyFilled(st, 4, shade_col(stripe_col, on_fire ? 0.48f : 1.0f));
            }
            // Glossy cockpit windshield & rear window
            ImVec2 wg[4] = {bilerp(q, 0.14f, 0.22f), bilerp(q, 0.86f, 0.22f), bilerp(q, 0.82f, 0.68f),
                bilerp(q, 0.18f, 0.68f)};
            dl->AddConvexPolyFilled(wg, 4, on_fire ? IM_COL32(28, 32, 38, 220) : glass_col);
            // Sky reflection highlight glint across windshield
            if (!on_fire) {
                ImVec2 gl[4] = {bilerp(q, 0.20f, 0.26f), bilerp(q, 0.80f, 0.26f), bilerp(q, 0.74f, 0.39f),
                    bilerp(q, 0.26f, 0.39f)};
                dl->AddConvexPolyFilled(gl, 4, IM_COL32(220, 242, 255, 95));
            }
        }
        if (fc.is_side && (stripe_col >> 24u) > 0u) {
            // Side racing stripe + dark wheel wells
            ImVec2 sb[4] = {bilerp(q, 0.04f, 0.42f), bilerp(q, 0.96f, 0.42f), bilerp(q, 0.96f, 0.56f),
                bilerp(q, 0.04f, 0.56f)};
            dl->AddConvexPolyFilled(sb, 4, shade_col(stripe_col, on_fire ? 0.45f : fc.shade));
            const float wr = std::clamp(std::hypot(q[1].x - q[0].x, q[1].y - q[0].y) * 0.105f, 2.0f, 28.0f);
            dl->AddCircleFilled(bilerp(q, 0.22f, 0.10f), wr, IM_COL32(18, 20, 24, 245), 16);
            dl->AddCircleFilled(bilerp(q, 0.22f, 0.10f), wr * 0.52f, IM_COL32(168, 176, 190, 235), 12);
            dl->AddCircleFilled(bilerp(q, 0.78f, 0.10f), wr, IM_COL32(18, 20, 24, 245), 16);
            dl->AddCircleFilled(bilerp(q, 0.78f, 0.10f), wr * 0.52f, IM_COL32(168, 176, 190, 235), 12);
        }
        if (fc.is_front && headlights && !on_fire) {
            const float r = std::clamp(std::hypot(q[1].x - q[0].x, q[1].y - q[0].y) * 0.085f, 1.8f, 11.0f);
            for (float u : {0.22f, 0.78f}) {
                const ImVec2 lp = bilerp(q, u, 0.50f);
                dl->AddCircleFilled(lp, r * 1.65f, IM_COL32(255, 246, 200, 65), 20);
                dl->AddCircleFilled(lp, r * 0.85f, IM_COL32(255, 252, 236, 250), 16);
            }
        }
        if (fc.is_back && taillights && !on_fire) {
            const float r = std::clamp(std::hypot(q[1].x - q[0].x, q[1].y - q[0].y) * 0.085f, 1.8f, 11.0f);
            for (float u : {0.22f, 0.78f}) {
                const ImVec2 lp = bilerp(q, u, 0.56f);
                dl->AddCircleFilled(lp, r * 1.55f, IM_COL32(255, 34, 24, 90), 20);
                dl->AddCircleFilled(lp, r * 0.85f, IM_COL32(255, 68, 44, 250), 16);
            }
        }
    }

    // Optional GT rear wing for Ridge Racer sports machines
    if (has_wing) {
        const Vec3 wl[4] = {
            {-half.x * 0.96f, half.y * 1.38f, -half.z * 0.96f},
            {half.x * 0.96f, half.y * 1.38f, -half.z * 0.96f},
            {half.x * 0.96f, half.y * 1.32f, -half.z * 0.68f},
            {-half.x * 0.96f, half.y * 1.32f, -half.z * 0.68f},
        };
        ImVec2 wp[4];
        bool ok = true;
        for (int i = 0; i < 4; ++i) ok &= project(cam, center + rotate_euler(wl[i], pitch, yaw, roll), wp[i]);
        if (ok) {
            dl->AddConvexPolyFilled(wp, 4, shade_col(base_col, on_fire ? 0.35f : 0.72f));
            dl->AddPolyline(wp, 4, shade_col(stripe_col, 0.85f), ImDrawFlags_Closed, 1.4f);
        }
    }
}

struct Particle {
    Vec3 pos{};
    Vec3 vel{};
    float life{};
    float max_life{};
    float size{};
    ImU32 color{};
    bool smoke{};
};

struct TrafficCar {
    Vec3 pos{};
    Vec3 vel{};
    Vec3 half{1.05f, 0.70f, 2.3f};
    float pitch{}, yaw{}, roll{};
    float wpitch{}, wyaw{}, wroll{};
    ImU32 color{};
    ImU32 stripe{};
    bool wrecked{};
    bool near_missed{};
    bool is_truck{};
};

enum class Phase { CarSelect, Driving, ImpactTime, FinalScore };

struct Game {
    bool open{};
    Phase phase{Phase::CarSelect};
    int selected_car{0};
    float preview_angle{0.6f};
    std::uint32_t rng{0x5A17C391u};

    // Live Ridge Racer 2 road & skybox textures (ImGui managed textures)
    static constexpr int kRoadTexW = 256;
    static constexpr int kRoadTexH = 256;
    static constexpr int kSkyTexW = 512;
    static constexpr int kSkyTexH = 128;
    ImTextureData *road_tex{};
    ImTextureData *sky_tex{};
    gpu::rr2_shared::TextureImage road_src;
    gpu::rr2_shared::TextureImage sky_src;
    bool using_live_road{};
    bool using_live_sky{};

    // Player car state (Z = forward distance from starting line in meters)
    Vec3 pos{0.0f, 0.60f, 0.0f};
    Vec3 vel{0.0f, 0.0f, 44.0f};
    float pitch{}, yaw{}, roll{};
    float wpitch{}, wyaw{}, wroll{};
    float nitro{3.0f}; // 3 Ridge Racer Nitrous tanks (0..3)
    bool boosting{};
    float boost_shake{};

    // Crash & score stats
    float crash_start_z{};
    float impact_speed_kmh{};
    float slowmo_timer{};
    float rest_timer{};
    float cam_orbit{};
    float flash_alpha{};
    float shake{};
    int wrecks{};
    int near_misses{};
    float best_distance{};
    std::string banner_text;
    float banner_timer{};

    // Camera state
    Vec3 cam_pos{0.0f, 3.2f, -9.0f};
    float cam_yaw{};
    float cam_pitch{-0.15f};

    std::vector<TrafficCar> traffic;
    std::vector<Particle> particles;
    float next_spawn_z{75.0f};

    std::chrono::steady_clock::time_point last_tick{};
    bool has_tick{};
    bool prev_restart_key{};
    bool prev_left_key{};
    bool prev_right_key{};
    bool prev_confirm_key{};
    bool prev_change_car_key{};

    const MachineSpec &machine() const {
        return kMachines[static_cast<std::size_t>(std::clamp(selected_car, 0, static_cast<int>(kMachines.size()) - 1))];
    }

    float rand01() {
        rng = rng * 1664525u + 1013904223u;
        return static_cast<float>((rng >> 8u) & 0xFFFFFFu) / 16777216.0f;
    }

    static float road_center_x(float z) {
        return std::sin(z * 0.0042f) * 14.0f + std::sin(z * 0.0017f + 1.2f) * 9.0f;
    }

    static float road_slope_x(float z) {
        return std::cos(z * 0.0042f) * (14.0f * 0.0042f) + std::cos(z * 0.0017f + 1.2f) * (9.0f * 0.0017f);
    }

    static constexpr float kHalfRoad = 8.4f;
    static constexpr float kLaneOffsets[4] = {-5.7f, -1.9f, 1.9f, 5.7f};

    static void resample_rgba(const std::uint32_t *src, int sw, int sh, std::uint32_t *dst, int dw, int dh) {
        for (int y = 0; y < dh; ++y) {
            const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(sh) / static_cast<float>(dh) - 0.5f;
            const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, sh - 1);
            const int y1 = std::clamp(y0 + 1, 0, sh - 1);
            const float ty = std::clamp(fy - static_cast<float>(y0), 0.0f, 1.0f);
            for (int x = 0; x < dw; ++x) {
                const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(sw) / static_cast<float>(dw) - 0.5f;
                const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, sw - 1);
                const int x1 = std::clamp(x0 + 1, 0, sw - 1);
                const float tx = std::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);
                const std::uint32_t c00 = src[static_cast<std::size_t>(y0) * sw + x0];
                const std::uint32_t c10 = src[static_cast<std::size_t>(y0) * sw + x1];
                const std::uint32_t c01 = src[static_cast<std::size_t>(y1) * sw + x0];
                const std::uint32_t c11 = src[static_cast<std::size_t>(y1) * sw + x1];
                std::uint32_t out = 0xFF000000u;
                for (int ch = 0; ch < 3; ++ch) {
                    const float p00 = static_cast<float>((c00 >> (ch * 8)) & 0xFFu);
                    const float p10 = static_cast<float>((c10 >> (ch * 8)) & 0xFFu);
                    const float p01 = static_cast<float>((c01 >> (ch * 8)) & 0xFFu);
                    const float p11 = static_cast<float>((c11 >> (ch * 8)) & 0xFFu);
                    const float top = p00 + (p10 - p00) * tx;
                    const float bot = p01 + (p11 - p01) * tx;
                    const auto v = static_cast<std::uint32_t>(std::clamp(std::lround(top + (bot - top) * ty), 0l, 255l));
                    out |= (v << (ch * 8));
                }
                dst[static_cast<std::size_t>(y) * dw + x] = out;
            }
        }
    }

    void build_fallback_textures() {
        // High-detail Seaside Route 765 asphalt grain + tire grooves fallback
        if (road_tex == nullptr) {
            road_tex = new ImTextureData();
            road_tex->Create(ImTextureFormat_RGBA32, kRoadTexW, kRoadTexH);
            ImGui::RegisterUserTexture(road_tex);
            auto *px = static_cast<std::uint32_t *>(road_tex->GetPixels());
            std::uint32_t h = 0x12345678u;
            for (int y = 0; y < kRoadTexH; ++y) {
                for (int x = 0; x < kRoadTexW; ++x) {
                    h = h * 1664525u + 1013904223u;
                    const int grain = static_cast<int>((h >> 24u) % 19u) - 9;
                    const float u = static_cast<float>(x) / static_cast<float>(kRoadTexW);
                    // Subtle dark tire wear tracks in each of the 4 lanes
                    const float lane_p = std::fmod(u * 4.0f, 1.0f);
                    const float wear = (std::fabs(lane_p - 0.30f) < 0.08f || std::fabs(lane_p - 0.70f) < 0.08f) ? -9.0f : 0.0f;
                    const int base = std::clamp(static_cast<int>(54.0f + wear) + grain, 28, 88);
                    px[static_cast<std::size_t>(y) * kRoadTexW + x] = IM_COL32(base, base + 3, base + 9, 255);
                }
            }
        }
        // Ridge Racer Seaside Route 765 bright coastal sky & clouds fallback
        if (sky_tex == nullptr) {
            sky_tex = new ImTextureData();
            sky_tex->Create(ImTextureFormat_RGBA32, kSkyTexW, kSkyTexH);
            ImGui::RegisterUserTexture(sky_tex);
            auto *px = static_cast<std::uint32_t *>(sky_tex->GetPixels());
            for (int y = 0; y < kSkyTexH; ++y) {
                const float v = static_cast<float>(y) / static_cast<float>(kSkyTexH - 1);
                for (int x = 0; x < kSkyTexW; ++x) {
                    const float u = static_cast<float>(x) / static_cast<float>(kSkyTexW);
                    const float ang = u * 6.2831853f;
                    const float c1 = 0.5f + 0.5f * std::sin(ang * 3.0f + v * 5.0f) * std::cos(ang * 2.0f - v * 3.0f);
                    const float c2 = 0.5f + 0.5f * std::sin(ang * 7.0f - v * 8.0f + 1.1f);
                    const float cloud = std::clamp((c1 * 0.65f + c2 * 0.35f - 0.52f) * 2.4f, 0.0f, 1.0f) *
                        std::sin(std::clamp(v, 0.0f, 1.0f) * 3.14159f);
                    // Vivid Ridge Racer coastal azure zenith -> sunny golden-cyan horizon
                    float r = 24.0f + 190.0f * std::pow(v, 1.65f);
                    float g = 104.0f + 132.0f * std::pow(v, 1.15f);
                    float b = 216.0f + 34.0f * std::pow(v, 0.8f);
                    r = r + (250.0f - r) * cloud * 0.72f;
                    g = g + (248.0f - g) * cloud * 0.72f;
                    b = b + (246.0f - b) * cloud * 0.65f;
                    px[static_cast<std::size_t>(y) * kSkyTexW + x] = IM_COL32(
                        std::clamp(static_cast<int>(r), 0, 255),
                        std::clamp(static_cast<int>(g), 0, 255),
                        std::clamp(static_cast<int>(b), 0, 255), 255);
                }
            }
        }
    }

    void sync_live_rr2_textures() {
        build_fallback_textures();
        if (gpu::rr2_shared::copy_road(road_src) && !road_src.rgba.empty()) {
            auto *dst = static_cast<std::uint32_t *>(road_tex->GetPixels());
            resample_rgba(road_src.rgba.data(), static_cast<int>(road_src.width), static_cast<int>(road_src.height), dst,
                kRoadTexW, kRoadTexH);
            if (road_tex->Status == ImTextureStatus_OK || road_tex->Status == ImTextureStatus_WantUpdates)
                ImTextureDataQueueUpload(road_tex, 0, 0, kRoadTexW, kRoadTexH);
            using_live_road = true;
        }
        if (gpu::rr2_shared::copy_sky(sky_src) && !sky_src.rgba.empty()) {
            auto *dst = static_cast<std::uint32_t *>(sky_tex->GetPixels());
            resample_rgba(sky_src.rgba.data(), static_cast<int>(sky_src.width), static_cast<int>(sky_src.height), dst,
                kSkyTexW, kSkyTexH);
            if (sky_tex->Status == ImTextureStatus_OK || sky_tex->Status == ImTextureStatus_WantUpdates)
                ImTextureDataQueueUpload(sky_tex, 0, 0, kSkyTexW, kSkyTexH);
            using_live_sky = true;
        }
    }

    void start_run() {
        const MachineSpec &m = machine();
        phase = Phase::Driving;
        pos = {road_center_x(0.0f) + 1.9f, m.half.y, 0.0f};
        vel = {0.0f, 0.0f, m.max_speed * 0.62f};
        pitch = yaw = roll = 0.0f;
        wpitch = wyaw = wroll = 0.0f;
        nitro = 3.0f;
        boosting = false;
        boost_shake = 0.0f;
        crash_start_z = 0.0f;
        impact_speed_kmh = 0.0f;
        slowmo_timer = 0.0f;
        rest_timer = 0.0f;
        cam_orbit = 0.35f;
        flash_alpha = 0.0f;
        shake = 0.0f;
        wrecks = 0;
        near_misses = 0;
        banner_text = std::string(m.maker) + " " + m.name + "  —  DODGE TRAFFIC OR CAUSE HAVOC!";
        banner_timer = 2.6f;
        cam_pos = {pos.x, 3.2f, -9.0f};
        cam_yaw = 0.0f;
        cam_pitch = -0.15f;
        traffic.clear();
        particles.clear();
        next_spawn_z = 80.0f;
        for (int i = 0; i < 18; ++i) spawn_wave();
    }

    void open_car_select() {
        open = true;
        phase = Phase::CarSelect;
        has_tick = false;
        preview_angle = 0.65f;
    }

    void spawn_wave() {
        static constexpr ImU32 kCarColors[] = {
            IM_COL32(232, 236, 244, 255), IM_COL32(42, 134, 232, 255), IM_COL32(242, 186, 36, 255),
            IM_COL32(44, 194, 128, 255),  IM_COL32(182, 76, 224, 255), IM_COL32(236, 114, 42, 255),
            IM_COL32(126, 140, 162, 255),
        };
        const int count = (rand01() < 0.42f) ? 2 : 1;
        int used_lane = -1;
        for (int k = 0; k < count; ++k) {
            int lane = static_cast<int>(rand01() * 4.0f) & 3;
            if (lane == used_lane) lane = (lane + 1 + static_cast<int>(rand01() * 2.0f)) & 3;
            used_lane = lane;
            TrafficCar car{};
            const float z = next_spawn_z + rand01() * 14.0f;
            car.is_truck = rand01() < 0.24f;
            car.half = car.is_truck ? Vec3{1.22f, 1.38f, 4.1f} : Vec3{1.02f, 0.64f, 2.25f};
            car.pos = {road_center_x(z) + kLaneOffsets[lane], car.half.y, z};
            car.vel = {0.0f, 0.0f, -(24.0f + rand01() * 20.0f)};
            car.yaw = 3.1415926f + std::atan(road_slope_x(z));
            car.color = car.is_truck ? IM_COL32(198, 206, 218, 255)
                                     : kCarColors[static_cast<int>(rand01() * 7.0f) % 7];
            car.stripe = car.is_truck ? IM_COL32(216, 44, 48, 255) : IM_COL32(250, 250, 255, 190);
            traffic.push_back(car);
        }
        next_spawn_z += 23.0f + rand01() * 19.0f;
    }

    void spawn_explosion(const Vec3 &at, int count, float power) {
        for (int i = 0; i < count; ++i) {
            Particle p{};
            p.pos = at + Vec3{(rand01() - 0.5f) * 1.6f, (rand01() - 0.2f) * 1.2f, (rand01() - 0.5f) * 1.6f};
            const float a = rand01() * 6.28318f;
            const float sp = (4.0f + rand01() * 18.0f) * power;
            p.vel = {std::cos(a) * sp, (5.0f + rand01() * 16.0f) * power, std::sin(a) * sp + vel.z * 0.35f};
            p.smoke = (i % 3) == 0;
            p.max_life = p.smoke ? (0.9f + rand01() * 1.1f) : (0.35f + rand01() * 0.65f);
            p.life = p.max_life;
            p.size = p.smoke ? (0.9f + rand01() * 1.2f) : (0.35f + rand01() * 0.65f);
            p.color = p.smoke ? IM_COL32(50, 54, 62, 185)
                              : (rand01() < 0.5f ? IM_COL32(255, 195, 65, 245) : IM_COL32(255, 86, 28, 245));
            particles.push_back(p);
        }
    }

    void trigger_crash(TrafficCar &hit) {
        const MachineSpec &m = machine();
        phase = Phase::ImpactTime;
        crash_start_z = pos.z;
        impact_speed_kmh = std::hypot(vel.x, vel.z) * 3.6f;
        slowmo_timer = 0.0f;
        rest_timer = 0.0f;
        flash_alpha = 0.72f;
        shake = 1.4f;
        cam_orbit = (pos.x < hit.pos.x) ? -0.44f : 0.44f;
        wrecks = 1;
        banner_text = "IMPACT TIME!  USE A / D FOR AFTERTOUCH HAVOC";
        banner_timer = 3.5f;

        const float side = (pos.x >= hit.pos.x) ? 1.0f : -1.0f;
        const float spd = std::max(vel.z, 40.0f);
        vel.x = side * (8.0f + rand01() * 9.0f) + vel.x * 0.5f;
        vel.y = (10.5f + std::min(spd * 0.14f, 11.0f)) * m.crash_bounce;
        vel.z = spd * m.crash_carry + 8.0f;
        wpitch = 4.5f + rand01() * 5.0f;
        wyaw = side * (3.5f + rand01() * 4.5f);
        wroll = -side * (6.0f + rand01() * 6.5f);

        hit.wrecked = true;
        hit.vel.x = -side * (10.0f + rand01() * 8.0f);
        hit.vel.y = hit.is_truck ? 6.5f : (11.0f + rand01() * 6.0f);
        hit.vel.z = spd * (hit.is_truck ? 0.35f : 0.72f);
        hit.wpitch = -3.8f - rand01() * 4.0f;
        hit.wyaw = -side * (3.0f + rand01() * 4.0f);
        hit.wroll = side * (4.5f + rand01() * 5.5f);
        spawn_explosion((pos + hit.pos) * 0.5f, 38, 1.15f);
    }

    void step(float real_dt) {
        const bool *keys = SDL_GetKeyboardState(nullptr);
        const bool left = (keys && (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT])) ||
            ImGui::IsKeyDown(ImGuiKey_A) || ImGui::IsKeyDown(ImGuiKey_LeftArrow) ||
            ImGui::IsKeyDown(ImGuiKey_GamepadDpadLeft);
        const bool right = (keys && (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT])) ||
            ImGui::IsKeyDown(ImGuiKey_D) || ImGui::IsKeyDown(ImGuiKey_RightArrow) ||
            ImGui::IsKeyDown(ImGuiKey_GamepadDpadRight);
        const bool accel = (keys && (keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_Z] ||
            keys[SDL_SCANCODE_SPACE])) || ImGui::IsKeyDown(ImGuiKey_W) || ImGui::IsKeyDown(ImGuiKey_UpArrow) ||
            ImGui::IsKeyDown(ImGuiKey_Z) || ImGui::IsKeyDown(ImGuiKey_Space) ||
            ImGui::IsKeyDown(ImGuiKey_GamepadFaceDown);
        const bool brake = (keys && (keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN])) ||
            ImGui::IsKeyDown(ImGuiKey_S) || ImGui::IsKeyDown(ImGuiKey_DownArrow) ||
            ImGui::IsKeyDown(ImGuiKey_GamepadFaceLeft);
        const bool boost_key = (keys && (keys[SDL_SCANCODE_E] || keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT])) ||
            ImGui::IsKeyDown(ImGuiKey_E) || ImGui::IsKeyDown(ImGuiKey_LeftShift) ||
            ImGui::IsKeyDown(ImGuiKey_GamepadR1);
        const bool restart_key = (keys && (keys[SDL_SCANCODE_R] || keys[SDL_SCANCODE_RETURN])) ||
            ImGui::IsKeyDown(ImGuiKey_R) || ImGui::IsKeyDown(ImGuiKey_Enter) ||
            ImGui::IsKeyDown(ImGuiKey_GamepadStart);
        const bool confirm_key = (keys && (keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_SPACE] || keys[SDL_SCANCODE_Z])) ||
            ImGui::IsKeyDown(ImGuiKey_Enter) || ImGui::IsKeyDown(ImGuiKey_Space) || ImGui::IsKeyDown(ImGuiKey_Z) ||
            ImGui::IsKeyDown(ImGuiKey_GamepadFaceDown);
        const bool change_car_key = (keys && keys[SDL_SCANCODE_C]) || ImGui::IsKeyDown(ImGuiKey_C) ||
            ImGui::IsKeyDown(ImGuiKey_GamepadFaceUp);

        if (phase == Phase::CarSelect) {
            preview_angle += real_dt * 0.78f;
            if (left && !prev_left_key)
                selected_car = (selected_car + static_cast<int>(kMachines.size()) - 1) % static_cast<int>(kMachines.size());
            if (right && !prev_right_key)
                selected_car = (selected_car + 1) % static_cast<int>(kMachines.size());
            if (confirm_key && !prev_confirm_key) start_run();
            prev_left_key = left;
            prev_right_key = right;
            prev_confirm_key = confirm_key;
            prev_restart_key = restart_key;
            prev_change_car_key = change_car_key;
            return;
        }

        if (change_car_key && !prev_change_car_key && phase != Phase::Driving) {
            phase = Phase::CarSelect;
            prev_change_car_key = change_car_key;
            return;
        }
        if (restart_key && !prev_restart_key && (phase == Phase::FinalScore || phase == Phase::ImpactTime)) {
            start_run();
            prev_restart_key = restart_key;
            return;
        }
        prev_left_key = left;
        prev_right_key = right;
        prev_confirm_key = confirm_key;
        prev_restart_key = restart_key;
        prev_change_car_key = change_car_key;

        if (banner_timer > 0.0f) banner_timer = std::max(0.0f, banner_timer - real_dt);
        if (flash_alpha > 0.0f) flash_alpha = std::max(0.0f, flash_alpha - real_dt * 1.9f);
        if (shake > 0.0f) shake = std::max(0.0f, shake - real_dt * 2.4f);

        const float time_scale = (phase == Phase::ImpactTime) ? 0.26f : 1.0f;
        const float dt = real_dt * time_scale;
        const MachineSpec &m = machine();

        if (phase == Phase::Driving) {
            boosting = boost_key && nitro > 0.04f;
            if (boosting) {
                nitro = std::max(0.0f, nitro - real_dt * 0.34f);
                boost_shake = std::min(1.0f, boost_shake + real_dt * 4.0f);
            } else {
                nitro = std::min(3.0f, nitro + real_dt * 0.10f);
                boost_shake = std::max(0.0f, boost_shake - real_dt * 4.0f);
            }

            const float target_spd = boosting ? m.nitro_speed : (accel ? m.max_speed : (brake ? 24.0f : m.max_speed * 0.68f));
            const float accel_rate = boosting ? 54.0f : (accel ? 26.0f : (brake ? 46.0f : 10.0f));
            if (vel.z < target_spd) vel.z = std::min(target_spd, vel.z + accel_rate * dt);
            else vel.z = std::max(target_spd, vel.z - accel_rate * dt);

            const float steer = (right ? 1.0f : 0.0f) - (left ? 1.0f : 0.0f);
            const float prev_z = pos.z;
            pos.z += vel.z * dt;
            const float road_delta = road_center_x(pos.z) - road_center_x(prev_z);
            vel.x += (steer * m.steer_rate - vel.x) * std::min(1.0f, dt * 11.5f);
            pos.x += vel.x * dt + road_delta;
            const float rc = road_center_x(pos.z);
            const float min_x = rc - kHalfRoad + m.half.x + 0.15f;
            const float max_x = rc + kHalfRoad - m.half.x - 0.15f;
            if (pos.x < min_x) {
                pos.x = min_x;
                vel.x = std::max(0.0f, vel.x);
            } else if (pos.x > max_x) {
                pos.x = max_x;
                vel.x = std::min(0.0f, vel.x);
            }
            pos.y = m.half.y;
            const float road_yaw = std::atan(road_slope_x(pos.z));
            yaw = road_yaw + vel.x * 0.012f;
            roll = -vel.x * 0.0085f;
            pitch = boosting ? -0.025f : 0.0f;

            const Vec3 desired_cam{pos.x * 0.72f + rc * 0.28f, 3.0f + (boosting ? -0.22f : 0.0f),
                pos.z - (boosting ? 7.6f : 8.8f)};
            cam_pos = cam_pos + (desired_cam - cam_pos) * std::min(1.0f, real_dt * 12.0f);
            cam_yaw = road_yaw * 0.7f;
            cam_pitch = -0.14f;
        } else if (phase == Phase::ImpactTime) {
            slowmo_timer += real_dt;
            const float aftertouch = (right ? 1.0f : 0.0f) - (left ? 1.0f : 0.0f);
            vel.x += aftertouch * 14.0f * dt;
            vel.y -= 24.5f * dt;
            pos = pos + vel * dt;
            pitch += wpitch * dt;
            yaw += wyaw * dt;
            roll += wroll * dt;

            if (pos.y < m.half.y) {
                pos.y = m.half.y;
                if (vel.y < -3.2f) {
                    vel.y = -vel.y * 0.48f;
                    vel.x *= 0.86f;
                    vel.z *= 0.86f;
                    wpitch = (rand01() - 0.5f) * 8.0f;
                    wroll = (rand01() - 0.5f) * 9.0f;
                    shake = std::max(shake, 0.55f);
                    spawn_explosion({pos.x, 0.4f, pos.z}, 14, 0.72f);
                } else {
                    vel.y = 0.0f;
                    const float drag = std::exp(-1.12f * dt);
                    vel.x *= drag;
                    vel.z *= drag;
                    wpitch *= std::exp(-2.8f * dt);
                    wyaw *= std::exp(-2.4f * dt);
                    wroll *= std::exp(-2.8f * dt);
                    if (std::hypot(vel.x, vel.z) > 4.0f && rand01() < 0.65f) {
                        spawn_explosion({pos.x, 0.3f, pos.z}, 2, 0.42f);
                    }
                }
            }
            const float rc = road_center_x(pos.z);
            if (pos.x < rc - kHalfRoad + 1.0f) {
                pos.x = rc - kHalfRoad + 1.0f;
                vel.x = std::fabs(vel.x) * 0.72f + 3.0f;
                wroll = -wroll * 0.8f;
                shake = std::max(shake, 0.45f);
                spawn_explosion({pos.x - 0.8f, pos.y, pos.z}, 10, 0.65f);
            } else if (pos.x > rc + kHalfRoad - 1.0f) {
                pos.x = rc + kHalfRoad - 1.0f;
                vel.x = -std::fabs(vel.x) * 0.72f - 3.0f;
                wroll = -wroll * 0.8f;
                shake = std::max(shake, 0.45f);
                spawn_explosion({pos.x + 0.8f, pos.y, pos.z}, 10, 0.65f);
            }
            if (rand01() < 0.75f) {
                Particle p{};
                p.pos = pos + Vec3{(rand01() - 0.5f) * 1.2f, 0.4f, (rand01() - 0.5f) * 1.2f};
                p.vel = {(rand01() - 0.5f) * 3.0f, 3.0f + rand01() * 5.0f, vel.z * 0.2f};
                p.smoke = rand01() < 0.55f;
                p.max_life = p.smoke ? 1.3f : 0.45f;
                p.life = p.max_life;
                p.size = p.smoke ? 1.15f : 0.65f;
                p.color = p.smoke ? IM_COL32(42, 46, 54, 170) : IM_COL32(255, 132, 34, 235);
                particles.push_back(p);
            }

            cam_orbit += real_dt * 0.22f;
            const float orbit_dist = 11.5f + std::min(pos.y * 0.5f, 4.5f);
            const Vec3 desired{pos.x + std::sin(cam_orbit) * orbit_dist, std::max(3.6f, pos.y + 3.0f),
                pos.z - std::cos(cam_orbit) * orbit_dist};
            cam_pos = cam_pos + (desired - cam_pos) * std::min(1.0f, real_dt * 5.0f);
            const Vec3 to_car = pos - cam_pos;
            cam_yaw = std::atan2(to_car.x, std::max(0.5f, to_car.z));
            cam_pitch = std::atan2(to_car.y, std::hypot(to_car.x, to_car.z));

            const float speed = std::hypot(vel.x, vel.z);
            if (speed < 1.35f && pos.y <= m.half.y + 0.1f && std::fabs(vel.y) < 0.5f) {
                rest_timer += real_dt;
                if (rest_timer >= 1.1f) {
                    phase = Phase::FinalScore;
                    best_distance = std::max(best_distance, pos.z);
                }
            } else {
                rest_timer = 0.0f;
            }
        } else if (phase == Phase::FinalScore) {
            cam_orbit += real_dt * 0.35f;
            const Vec3 desired{pos.x + std::sin(cam_orbit) * 12.5f, 4.4f, pos.z - std::cos(cam_orbit) * 12.5f};
            cam_pos = cam_pos + (desired - cam_pos) * std::min(1.0f, real_dt * 4.0f);
            const Vec3 to_car = pos - cam_pos;
            cam_yaw = std::atan2(to_car.x, std::max(0.5f, to_car.z));
            cam_pitch = std::atan2(to_car.y, std::hypot(to_car.x, to_car.z));
            if (rand01() < 0.35f) {
                Particle p{};
                p.pos = pos + Vec3{(rand01() - 0.5f) * 1.1f, 0.5f, (rand01() - 0.5f) * 1.1f};
                p.vel = {(rand01() - 0.5f) * 1.5f, 3.2f + rand01() * 3.0f, (rand01() - 0.5f) * 1.5f};
                p.smoke = rand01() < 0.72f;
                p.max_life = 1.6f;
                p.life = p.max_life;
                p.size = p.smoke ? 1.25f : 0.55f;
                p.color = p.smoke ? IM_COL32(36, 40, 48, 155) : IM_COL32(255, 118, 28, 220);
                particles.push_back(p);
            }
        }

        while (next_spawn_z < pos.z + 320.0f) spawn_wave();

        for (auto &car : traffic) {
            if (!car.wrecked) {
                const float prev_z = car.pos.z;
                car.pos.z += car.vel.z * dt;
                car.pos.x += road_center_x(car.pos.z) - road_center_x(prev_z);
                car.yaw = 3.1415926f + std::atan(road_slope_x(car.pos.z));
            } else {
                car.vel.y -= 24.5f * dt;
                car.pos = car.pos + car.vel * dt;
                car.pitch += car.wpitch * dt;
                car.yaw += car.wyaw * dt;
                car.roll += car.wroll * dt;
                if (car.pos.y < car.half.y) {
                    car.pos.y = car.half.y;
                    if (car.vel.y < -3.0f) {
                        car.vel.y = -car.vel.y * 0.42f;
                        car.vel.x *= 0.84f;
                        car.vel.z *= 0.82f;
                        spawn_explosion({car.pos.x, 0.4f, car.pos.z}, 8, 0.55f);
                    } else {
                        car.vel.y = 0.0f;
                        car.vel.x *= std::exp(-1.5f * dt);
                        car.vel.z *= std::exp(-1.5f * dt);
                        car.wpitch *= std::exp(-3.0f * dt);
                        car.wroll *= std::exp(-3.0f * dt);
                    }
                }
            }

            const float dx = std::fabs(pos.x - car.pos.x);
            const float dy = std::fabs(pos.y - car.pos.y);
            const float dz = std::fabs(pos.z - car.pos.z);
            const float hit_x = m.half.x + car.half.x;
            const float hit_y = m.half.y + car.half.y + 0.15f;
            const float hit_z = m.half.z + car.half.z;

            if (phase == Phase::Driving && !car.wrecked) {
                if (dx < hit_x && dy < hit_y && dz < hit_z) {
                    trigger_crash(car);
                } else if (!car.near_missed && car.pos.z < pos.z && dz < 6.0f && dx < hit_x + 1.85f) {
                    car.near_missed = true;
                    ++near_misses;
                    nitro = std::min(3.0f, nitro + 0.40f);
                    banner_text = "NEAR MISS!  +NITROUS";
                    banner_timer = 1.1f;
                }
            } else if (phase == Phase::ImpactTime && !car.wrecked) {
                if (dx < hit_x + 0.45f && dy < hit_y + 0.8f && dz < hit_z + 0.45f) {
                    car.wrecked = true;
                    ++wrecks;
                    const float side = (car.pos.x >= pos.x) ? 1.0f : -1.0f;
                    car.vel.x = side * (9.0f + rand01() * 10.0f);
                    car.vel.y = 9.0f + rand01() * 8.0f;
                    car.vel.z = vel.z * 0.65f + 12.0f;
                    car.wpitch = -4.0f - rand01() * 4.0f;
                    car.wroll = side * (5.0f + rand01() * 5.0f);
                    vel.z = vel.z * 0.96f + 6.5f * m.crash_carry;
                    vel.y = std::max(vel.y, 6.2f * m.crash_bounce);
                    shake = 1.1f;
                    flash_alpha = std::max(flash_alpha, 0.50f);
                    banner_text = "PILE-UP HAVOC x" + std::to_string(wrecks) + "!";
                    banner_timer = 1.8f;
                    spawn_explosion((pos + car.pos) * 0.5f, 28, 1.05f);
                }
            }
        }

        for (std::size_t i = 0; i < traffic.size(); ++i) {
            if (!traffic[i].wrecked) continue;
            for (std::size_t j = 0; j < traffic.size(); ++j) {
                if (i == j || traffic[j].wrecked) continue;
                const auto &a = traffic[i];
                auto &b = traffic[j];
                if (std::fabs(a.pos.x - b.pos.x) < a.half.x + b.half.x &&
                    std::fabs(a.pos.z - b.pos.z) < a.half.z + b.half.z && std::fabs(a.pos.y - b.pos.y) < 2.2f) {
                    b.wrecked = true;
                    ++wrecks;
                    b.vel = {a.vel.x * 0.6f + (rand01() - 0.5f) * 8.0f, 8.5f, a.vel.z * 0.5f + 6.0f};
                    b.wpitch = 4.0f;
                    b.wroll = -5.0f;
                    banner_text = "CHAIN REACTION x" + std::to_string(wrecks) + "!";
                    banner_timer = 1.6f;
                    spawn_explosion((a.pos + b.pos) * 0.5f, 18, 0.85f);
                }
            }
        }

        traffic.erase(std::remove_if(traffic.begin(), traffic.end(),
                          [&](const TrafficCar &c) { return c.pos.z < cam_pos.z - 45.0f; }),
            traffic.end());

        for (auto &p : particles) {
            p.life -= real_dt * (phase == Phase::ImpactTime ? 0.55f : 1.0f);
            p.vel.y += (p.smoke ? 2.5f : -16.0f) * dt;
            p.pos = p.pos + p.vel * dt;
        }
        particles.erase(
            std::remove_if(particles.begin(), particles.end(), [](const Particle &p) { return p.life <= 0.0f; }),
            particles.end());
    }

    void render_car_select(ImDrawList *dl, float w, float h) {
        // Authentic Ridge Racer 2 silver-white-red Machine Selection aesthetic!
        dl->AddRectFilledMultiColor({0, 0}, {w, h}, IM_COL32(236, 240, 246, 255), IM_COL32(216, 224, 236, 255),
            IM_COL32(182, 192, 208, 255), IM_COL32(204, 212, 226, 255));
        // Subtle RR2 diagonal speed slashes
        for (int i = 0; i < 4; ++i) {
            const float x = w * (0.08f + i * 0.035f);
            dl->AddQuadFilled({x, 0}, {x + 18.0f, 0}, {x - h * 0.35f + 18.0f, h}, {x - h * 0.35f, h},
                IM_COL32(255, 255, 255, 90));
        }
        // Top Ridge Racer crimson-black header bar
        dl->AddRectFilledMultiColor({0, 0}, {w, 64.0f}, IM_COL32(18, 22, 30, 245), IM_COL32(42, 48, 60, 240),
            IM_COL32(34, 38, 48, 240), IM_COL32(14, 18, 26, 245));
        dl->AddRectFilled({0, 60.0f}, {w, 64.0f}, IM_COL32(226, 36, 48, 255));
        dl->AddText(nullptr, 28.0f, {28.0f, 16.0f}, IM_COL32(255, 255, 255, 255),
            "RIDGE RACER 2  //  CRASH HAVOC — MACHINE SELECTION");
        const char *tex_badge = (using_live_road || using_live_sky) ? "LIVE RR2 TRACK ASSETS LOADED"
                                                                    : "SEASIDE ROUTE 765 COASTAL ASSETS";
        dl->AddText(nullptr, 15.0f, {w - 285.0f, 24.0f}, IM_COL32(140, 218, 255, 235), tex_badge);

        // 3D Showroom turntable preview on right half
        const MachineSpec &m = machine();
        Camera cam{};
        cam.w = w;
        cam.h = h;
        cam.cx = w * 0.65f;
        cam.cy = h * 0.36f;
        cam.focal = h * 0.78f;
        cam.pos = {0.0f, 1.85f, -6.2f};
        cam.pitch = -0.22f;

        // Turntable reflection disc
        ImVec2 disc_c;
        if (project(cam, {0.0f, 0.0f, 0.0f}, disc_c)) {
            dl->AddEllipseFilled(disc_c, {w * 0.22f, h * 0.095f}, IM_COL32(145, 158, 178, 175), 0.0f, 40);
            dl->AddEllipse(disc_c, {w * 0.22f, h * 0.095f}, IM_COL32(226, 36, 48, 210), 0.0f, 40, 2.5f);
            dl->AddEllipseFilled(disc_c, {w * 0.14f, h * 0.055f}, IM_COL32(24, 30, 42, 130), 0.0f, 32);
        }
        draw_box3d(dl, cam, {0.0f, m.half.y, 0.0f}, m.half, 0.0f, preview_angle, 0.0f, m.body_col, m.stripe_col,
            m.glass_col, true, true, false, m.has_wing);

        // Left-side machine info & clickable roster (authentic RR2 red gradient highlight!)
        const float px = 28.0f;
        float py = 86.0f;
        const float lw = std::min(340.0f, w * 0.34f);
        for (int i = 0; i < static_cast<int>(kMachines.size()); ++i) {
            const MachineSpec &spec = kMachines[static_cast<std::size_t>(i)];
            const bool sel = (i == selected_car);
            const ImVec2 r0{px, py}, r1{px + lw, py + 48.0f};
            const ImVec2 mp = ImGui::GetIO().MousePos;
            const bool hov = mp.x >= r0.x && mp.x <= r1.x && mp.y >= r0.y && mp.y <= r1.y;
            if (hov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) selected_car = i;
            if (sel) {
                dl->AddRectFilledMultiColor(r0, r1, IM_COL32(222, 30, 42, 245), IM_COL32(222, 30, 42, 55),
                    IM_COL32(222, 30, 42, 55), IM_COL32(222, 30, 42, 245));
            } else {
                dl->AddRectFilled(r0, r1, hov ? IM_COL32(255, 255, 255, 195) : IM_COL32(255, 255, 255, 120), 4.0f);
            }
            dl->AddRectFilled({r0.x + 8.0f, r0.y + 10.0f}, {r0.x + 20.0f, r1.y - 10.0f}, spec.body_col, 2.0f);
            dl->AddText(nullptr, 13.0f, {r0.x + 30.0f, r0.y + 6.0f},
                sel ? IM_COL32(255, 232, 232, 240) : IM_COL32(72, 82, 98, 255), spec.maker);
            dl->AddText(nullptr, 21.0f, {r0.x + 30.0f, r0.y + 21.0f},
                sel ? IM_COL32(255, 255, 255, 255) : IM_COL32(24, 28, 36, 255), spec.name);
            py += 54.0f;
        }

        // Right-bottom machine specification card + START button (always fits cleanly at any window height)
        const float sx = w * 0.40f;
        const float card_h = 166.0f;
        const float sy = std::max(72.0f, h - 46.0f - card_h);
        const float sw = w * 0.57f;
        dl->AddRectFilled({sx, sy}, {sx + sw, sy + card_h}, IM_COL32(18, 24, 34, 232), 8.0f);
        dl->AddRect({sx, sy}, {sx + sw, sy + card_h}, IM_COL32(226, 36, 48, 225), 8.0f, 0, 1.6f);
        char title[128];
        std::snprintf(title, sizeof(title), "#%s  %s %s", m.number, m.maker, m.name);
        dl->AddText(nullptr, 23.0f, {sx + 18.0f, sy + 12.0f}, IM_COL32(255, 255, 255, 255), title);
        dl->AddText(nullptr, 14.0f, {sx + 18.0f, sy + 40.0f}, IM_COL32(170, 212, 255, 240), m.tagline);

        const struct {
            const char *lbl;
            int val;
            ImU32 col;
        } bars[4] = {
            {"TOP SPEED", m.stat_speed, IM_COL32(64, 192, 255, 255)},
            {"NITROUS", m.stat_nitro, IM_COL32(92, 138, 255, 255)},
            {"CRASH MASS", m.stat_mass, IM_COL32(255, 138, 42, 255)},
            {"HANDLING", m.stat_handling, IM_COL32(82, 224, 156, 255)},
        };
        float by = sy + 66.0f;
        for (const auto &b : bars) {
            dl->AddText(nullptr, 13.5f, {sx + 18.0f, by - 1.0f}, IM_COL32(215, 225, 240, 245), b.lbl);
            const float bx0 = sx + 116.0f, bx1 = sx + sw - 206.0f;
            dl->AddRectFilled({bx0, by + 2.0f}, {bx1, by + 12.0f}, IM_COL32(44, 52, 68, 220), 3.0f);
            dl->AddRectFilled({bx0, by + 2.0f}, {bx0 + (bx1 - bx0) * (static_cast<float>(b.val) / 10.0f), by + 12.0f},
                b.col, 3.0f);
            by += 22.0f;
        }

        // Big START CRASH HAVOC button cleanly inside the card
        const ImVec2 b0{sx + sw - 188.0f, sy + 72.0f}, b1{sx + sw - 16.0f, sy + 148.0f};
        const ImVec2 mp = ImGui::GetIO().MousePos;
        const bool bhov = mp.x >= b0.x && mp.x <= b1.x && mp.y >= b0.y && mp.y <= b1.y;
        if (bhov && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) start_run();
        dl->AddRectFilled(b0, b1, bhov ? IM_COL32(248, 52, 62, 255) : IM_COL32(216, 30, 44, 255), 8.0f);
        dl->AddRect(b0, b1, IM_COL32(255, 210, 214, 220), 8.0f, 0, 1.5f);
        dl->AddText(nullptr, 20.0f, {b0.x + 26.0f, b0.y + 14.0f}, IM_COL32(255, 255, 255, 255), "START RUN");
        dl->AddText(nullptr, 13.0f, {b0.x + 24.0f, b0.y + 42.0f}, IM_COL32(255, 228, 228, 235), "ENTER / SPACE");

        // Footer bar
        dl->AddRectFilled({0, h - 40.0f}, {w, h}, IM_COL32(20, 24, 32, 235));
        dl->AddText(nullptr, 15.0f, {28.0f, h - 29.0f}, IM_COL32(216, 226, 240, 240),
            "A / D or Click: Pick Machine    |    Enter / Space / Z: Start Crash Havoc    |    Esc / F7: Return to Ridge Racer 2");
    }

    void render(ImDrawList *dl, float w, float h) {
        sync_live_rr2_textures();
        if (phase == Phase::CarSelect) {
            render_car_select(dl, w, h);
            return;
        }

        Camera cam{};
        cam.w = w;
        cam.h = h;
        cam.cx = w * 0.5f;
        cam.cy = h * 0.45f;
        cam.focal = h * (boosting ? 0.94f : 1.05f);
        cam.pos = cam_pos;
        if (shake > 0.01f || boost_shake > 0.01f) {
            const float mag = shake * 0.36f + boost_shake * 0.055f;
            cam.pos.x += (rand01() - 0.5f) * mag;
            cam.pos.y += (rand01() - 0.5f) * mag;
        }
        cam.yaw = cam_yaw;
        cam.pitch = cam_pitch;

        // 1) Base-game Ridge Racer 2 Skybox panorama scrolling with camera yaw!
        const float horizon_y = std::clamp(cam.cy + std::tan(cam.pitch) * cam.focal, h * 0.16f, h * 0.68f);
        if (sky_tex != nullptr) {
            const float u_off = std::fmod(cam.yaw * 0.25f + 10.0f, 1.0f);
            const ImU32 sky_tint = (phase == Phase::ImpactTime) ? IM_COL32(255, 185, 145, 255) : IM_COL32(255, 255, 255, 255);
            dl->AddImage(sky_tex->GetTexRef(), {0, 0}, {w, horizon_y + 4.0f}, {u_off, 0.0f}, {u_off + 1.0f, 1.0f}, sky_tint);
        }
        // Seaside ocean & coastal horizon below the skybox
        dl->AddRectFilledMultiColor({0, horizon_y}, {w, h}, IM_COL32(22, 62, 92, 255), IM_COL32(22, 62, 92, 255),
            IM_COL32(18, 24, 34, 255), IM_COL32(18, 24, 34, 255));

        // 2) Textured 3D Ridge Racer highway segments (reusing base game's road texture!)
        constexpr float kSegLen = 10.0f;
        const float start_z = std::floor((cam.pos.z + 2.0f) / kSegLen) * kSegLen;
        for (int s = 34; s >= 0; --s) {
            const float z0 = start_z + static_cast<float>(s) * kSegLen;
            const float z1 = z0 + kSegLen;
            const float x0 = road_center_x(z0);
            const float x1 = road_center_x(z1);
            ImVec2 l0, r0, l1, r1;
            if (!project(cam, {x0 - kHalfRoad, 0.0f, z0}, l0) || !project(cam, {x0 + kHalfRoad, 0.0f, z0}, r0) ||
                !project(cam, {x1 - kHalfRoad, 0.0f, z1}, l1) || !project(cam, {x1 + kHalfRoad, 0.0f, z1}, r1))
                continue;

            const float fog = std::clamp(1.0f - static_cast<float>(s) / 36.0f, 0.14f, 1.0f);
            const int alt = (static_cast<int>(std::floor(z0 / kSegLen)) & 1);
            const int shade = static_cast<int>(192.0f + 63.0f * fog);
            if (road_tex != nullptr) {
                dl->AddImageQuad(road_tex->GetTexRef(), l0, r0, r1, l1, {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f},
                    {0.0f, 1.0f}, IM_COL32(shade, shade, shade, 255));
            } else {
                ImVec2 quad[4] = {l0, r0, r1, l1};
                dl->AddConvexPolyFilled(quad, 4, IM_COL32(46, 50, 60, 255));
            }

            // Perspective-true 3D double yellow center lines & dashed white lane dividers
            for (float off : {-0.14f, 0.14f}) {
                ImVec2 c0, c1;
                if (project(cam, {x0 + off, 0.03f, z0}, c0) && project(cam, {x1 + off, 0.03f, z1}, c1))
                    dl->AddLine(c0, c1, IM_COL32(236, 192, 48, static_cast<int>(235 * fog)), std::max(1.2f, 2.8f * fog));
            }
            if (alt) {
                for (float off : {-3.8f, 3.8f}) {
                    ImVec2 d0, d1;
                    if (project(cam, {x0 + off, 0.03f, z0 + 1.5f}, d0) &&
                        project(cam, {x1 + off, 0.03f, z1 - 1.5f}, d1))
                        dl->AddLine(d0, d1, IM_COL32(228, 234, 244, static_cast<int>(215 * fog)),
                            std::max(1.0f, 2.4f * fog));
                }
            }

            // Ridge Racer iconic red & white racing curbs + smooth metallic guard rails
            for (float side : {-1.0f, 1.0f}) {
                const float gx0 = x0 + side * kHalfRoad;
                const float gx1 = x1 + side * kHalfRoad;
                const float cx0 = x0 + side * (kHalfRoad - 0.55f);
                const float cx1 = x1 + side * (kHalfRoad - 0.55f);
                ImVec2 ca0, cb0, ca1, cb1;
                if (project(cam, {cx0, 0.02f, z0}, ca0) && project(cam, {gx0, 0.02f, z0}, cb0) &&
                    project(cam, {gx1, 0.02f, z1}, cb1) && project(cam, {cx1, 0.02f, z1}, ca1)) {
                    ImVec2 cq[4] = {ca0, cb0, cb1, ca1};
                    const ImU32 curb = alt ? IM_COL32(218, 38, 46, 255) : IM_COL32(236, 240, 248, 255);
                    dl->AddConvexPolyFilled(cq, 4, shade_col(curb, 0.45f + 0.55f * fog));
                }
                ImVec2 gb0, gt0, gb1, gt1;
                if (project(cam, {gx0, 0.35f, z0}, gb0) && project(cam, {gx0, 1.05f, z0}, gt0) &&
                    project(cam, {gx1, 0.35f, z1}, gb1) && project(cam, {gx1, 1.05f, z1}, gt1)) {
                    ImVec2 rq[4] = {gb0, gt0, gt1, gb1};
                    const int gcol = static_cast<int>((alt ? 186 : 164) * (0.45f + 0.55f * fog));
                    dl->AddConvexPolyFilled(rq, 4, IM_COL32(gcol, gcol + 6, gcol + 14, 248));
                    dl->AddLine(gt0, gt1, IM_COL32(242, 246, 255, static_cast<int>(210 * fog)), 1.6f);
                }
            }

            // Ridge Racer overhead highway gantries every 12 segments
            const int seg_id = static_cast<int>(std::floor(z0 / kSegLen));
            if (seg_id > 0 && (seg_id % 12) == 0) {
                ImVec2 pl0, pl1, pr0, pr1, bt0, bt1;
                if (project(cam, {x0 - kHalfRoad - 0.5f, 0.0f, z0}, pl0) &&
                    project(cam, {x0 - kHalfRoad - 0.5f, 6.8f, z0}, pl1) &&
                    project(cam, {x0 + kHalfRoad + 0.5f, 0.0f, z0}, pr0) &&
                    project(cam, {x0 + kHalfRoad + 0.5f, 6.8f, z0}, pr1) &&
                    project(cam, {x0 - kHalfRoad - 0.5f, 5.2f, z0}, bt0) &&
                    project(cam, {x0 + kHalfRoad + 0.5f, 5.2f, z0}, bt1)) {
                    const ImU32 steel = IM_COL32(198, 206, 218, static_cast<int>(235 * fog));
                    dl->AddLine(pl0, pl1, steel, std::max(2.0f, 4.5f * fog));
                    dl->AddLine(pr0, pr1, steel, std::max(2.0f, 4.5f * fog));
                    ImVec2 sign[4] = {bt0, bt1, pr1, pl1};
                    dl->AddConvexPolyFilled(sign, 4, IM_COL32(20, 48, 118, static_cast<int>(232 * fog)));
                    dl->AddPolyline(sign, 4, IM_COL32(236, 44, 52, static_cast<int>(240 * fog)), ImDrawFlags_Closed, 2.0f);
                }
            } else if ((seg_id % 4) == 0) {
                for (float side : {-1.0f, 1.0f}) {
                    ImVec2 pb, pt;
                    if (project(cam, {x0 + side * (kHalfRoad + 0.6f), 0.0f, z0}, pb) &&
                        project(cam, {x0 + side * (kHalfRoad + 0.6f), 6.0f, z0}, pt)) {
                        dl->AddLine(pb, pt, IM_COL32(102, 112, 128, static_cast<int>(210 * fog)), 2.0f);
                        const float lr = std::clamp(10.0f * fog, 1.5f, 10.0f);
                        dl->AddCircleFilled(pt, lr * 2.0f, IM_COL32(255, 224, 162, static_cast<int>(48 * fog)), 20);
                        dl->AddCircleFilled(pt, lr * 0.65f, IM_COL32(255, 246, 215, static_cast<int>(220 * fog)), 16);
                    }
                }
            }
        }

        // 3) Depth-sort & draw oncoming traffic + player's chosen Ridge Racer machine
        struct RenderCar {
            float depth{};
            bool is_player{};
            const TrafficCar *car{};
        };
        std::vector<RenderCar> draw_list;
        draw_list.reserve(traffic.size() + 1u);
        for (const auto &c : traffic) {
            ImVec2 dummy;
            float d = 0.0f;
            if (project(cam, c.pos, dummy, &d) && d < 320.0f) draw_list.push_back({d, false, &c});
        }
        {
            ImVec2 dummy;
            float d = 0.0f;
            if (project(cam, pos, dummy, &d)) draw_list.push_back({d, true, nullptr});
        }
        std::sort(draw_list.begin(), draw_list.end(),
            [](const RenderCar &a, const RenderCar &b) { return a.depth > b.depth; });

        const MachineSpec &m = machine();
        for (const auto &rc : draw_list) {
            if (rc.is_player) {
                ImVec2 sh;
                float sd = 0.0f;
                if (project(cam, {pos.x, 0.05f, pos.z}, sh, &sd)) {
                    const float sr = std::clamp(cam.focal * 1.4f / std::max(sd, 1.0f), 4.0f, 120.0f);
                    dl->AddEllipseFilled(sh, {sr * 1.2f, sr * 0.48f}, IM_COL32(0, 0, 0, 130), 0.0f, 20);
                }
                const bool wrecked = phase != Phase::Driving;
                draw_box3d(dl, cam, pos, m.half, pitch, yaw, roll, m.body_col, m.stripe_col, m.glass_col, false, true,
                    wrecked, m.has_wing);
            } else {
                const TrafficCar &c = *rc.car;
                ImVec2 sh;
                float sd = 0.0f;
                if (project(cam, {c.pos.x, 0.05f, c.pos.z}, sh, &sd)) {
                    const float sr = std::clamp(cam.focal * c.half.x * 1.3f / std::max(sd, 1.0f), 3.0f, 120.0f);
                    dl->AddEllipseFilled(sh, {sr * 1.25f, sr * 0.45f}, IM_COL32(0, 0, 0, 110), 0.0f, 16);
                }
                draw_box3d(dl, cam, c.pos, c.half, c.pitch, c.yaw, c.roll, c.color, c.stripe,
                    IM_COL32(36, 56, 82, 220), !c.wrecked, false, c.wrecked, false);
            }
        }

        // 4) Particles (fireballs, sparks, thick crash smoke)
        for (const auto &p : particles) {
            ImVec2 sp;
            float sd = 0.0f;
            if (!project(cam, p.pos, sp, &sd)) continue;
            const float a = std::clamp(p.life / std::max(p.max_life, 0.01f), 0.0f, 1.0f);
            const float rad = std::clamp(cam.focal * p.size * (p.smoke ? (1.8f - 0.8f * a) : a) / std::max(sd, 1.0f),
                1.5f, 64.0f);
            const ImU32 col = (p.color & 0x00FFFFFFu) |
                (static_cast<ImU32>(static_cast<float>((p.color >> 24u) & 0xFFu) * a) << 24u);
            dl->AddCircleFilled(sp, rad, col, 24);
        }

        // 5) Ridge Racer blue Nitrous speed streaks + Impact Time fiery vignette
        if (boosting && phase == Phase::Driving) {
            for (int i = 0; i < 24; ++i) {
                const float ang = static_cast<float>(i) * (6.28318f / 24.0f) + cam_pos.z * 0.03f;
                const float r0 = h * 0.34f;
                const float r1 = h * 0.72f;
                dl->AddLine({cam.cx + std::cos(ang) * r0, cam.cy + std::sin(ang) * r0},
                    {cam.cx + std::cos(ang) * r1, cam.cy + std::sin(ang) * r1}, IM_COL32(90, 198, 255, 115), 2.2f);
            }
        }
        if (phase == Phase::ImpactTime) {
            const ImU32 vig = IM_COL32(220, 88, 22, 62);
            const ImU32 clr = IM_COL32(220, 88, 22, 0);
            dl->AddRectFilledMultiColor({0, 0}, {w, h * 0.20f}, vig, vig, clr, clr);
            dl->AddRectFilledMultiColor({0, h * 0.80f}, {w, h}, clr, clr, vig, vig);
        }
        if (flash_alpha > 0.01f) {
            dl->AddRectFilled({0, 0}, {w, h}, IM_COL32(255, 220, 160, static_cast<int>(flash_alpha * 155.0f)));
        }

        // 6) Ridge Racer 2-styled HUD (Distance Score, 3-tank Nitrous bottles, Speed)
        char buf[160];
        const float kmh = std::hypot(vel.x, vel.z) * 3.6f;
        dl->AddRectFilled({18, 16}, {322, 112}, IM_COL32(12, 18, 28, 212), 8.0f);
        dl->AddRect({18, 16}, {322, 112},
            phase == Phase::ImpactTime ? IM_COL32(255, 148, 42, 230) : IM_COL32(72, 178, 255, 225), 8.0f, 0, 1.6f);
        dl->AddText(nullptr, 13.0f, {30, 24}, IM_COL32(150, 206, 255, 235), "DISTANCE FROM START (SCORE)");
        std::snprintf(buf, sizeof(buf), "%.1f m", std::max(0.0f, pos.z));
        dl->AddText(nullptr, 34.0f, {30, 42}, IM_COL32(255, 255, 255, 255), buf);
        // 3 Ridge Racer Nitrous tanks
        for (int t = 0; t < 3; ++t) {
            const float tx0 = 30.0f + t * 92.0f;
            const float tx1 = tx0 + 84.0f;
            const float fill = std::clamp(nitro - static_cast<float>(t), 0.0f, 1.0f);
            dl->AddRectFilled({tx0, 88.0f}, {tx1, 100.0f}, IM_COL32(34, 42, 58, 220), 4.0f);
            if (fill > 0.01f) {
                const ImU32 nc = (fill >= 0.99f) ? IM_COL32(64, 198, 255, 255) : IM_COL32(242, 196, 52, 235);
                dl->AddRectFilled({tx0, 88.0f}, {tx0 + (tx1 - tx0) * fill, 100.0f}, nc, 4.0f);
            }
            dl->AddRect({tx0, 88.0f}, {tx1, 100.0f}, IM_COL32(180, 218, 255, 170), 4.0f);
        }

        dl->AddRectFilled({w - 262.0f, 16}, {w - 18.0f, 104}, IM_COL32(12, 18, 28, 212), 8.0f);
        dl->AddRect({w - 262.0f, 16}, {w - 18.0f, 104}, IM_COL32(226, 36, 48, 215), 8.0f, 0, 1.5f);
        dl->AddText(nullptr, 13.0f, {w - 248.0f, 24},
            phase == Phase::ImpactTime ? IM_COL32(255, 164, 72, 250) : IM_COL32(190, 210, 234, 235),
            phase == Phase::ImpactTime ? "SLOW-MO IMPACT TIME" : m.name);
        std::snprintf(buf, sizeof(buf), "%.0f km/h", kmh);
        dl->AddText(nullptr, 32.0f, {w - 248.0f, 44}, IM_COL32(255, 255, 255, 255), buf);
        std::snprintf(buf, sizeof(buf), "HAVOC WRECKS: %d   BEST: %.0fm", wrecks, best_distance);
        dl->AddText(nullptr, 13.0f, {w - 248.0f, 82}, IM_COL32(255, 204, 118, 240), buf);

        if (banner_timer > 0.0f && !banner_text.empty()) {
            const float tw = ImGui::CalcTextSize(banner_text.c_str()).x * 1.25f + 44.0f;
            dl->AddRectFilled({w * 0.5f - tw * 0.5f, 116.0f}, {w * 0.5f + tw * 0.5f, 152.0f}, IM_COL32(14, 18, 26, 224),
                7.0f);
            dl->AddText(nullptr, 21.0f, {w * 0.5f - tw * 0.5f + 22.0f, 123.0f}, IM_COL32(255, 224, 112, 255),
                banner_text.c_str());
        }

        const char *hint =
            "A/D: Steer / Aftertouch  |  W/Z: Gas  |  E/Shift: Nitrous  |  C: Change Car  |  R: Retry  |  Esc/F7: Exit";
        const float hw = ImGui::CalcTextSize(hint).x + 28.0f;
        dl->AddRectFilled({w * 0.5f - hw * 0.5f, h - 34.0f}, {w * 0.5f + hw * 0.5f, h - 8.0f},
            IM_COL32(10, 14, 20, 215), 5.0f);
        dl->AddText(nullptr, 14.0f, {w * 0.5f - hw * 0.5f + 14.0f, h - 28.0f}, IM_COL32(215, 224, 238, 240), hint);

        if (phase == Phase::FinalScore) {
            const float cw = 490.0f, ch = 316.0f;
            const ImVec2 c0{w * 0.5f - cw * 0.5f, h * 0.5f - ch * 0.5f};
            const ImVec2 c1{c0.x + cw, c0.y + ch};
            dl->AddRectFilled(c0, c1, IM_COL32(14, 18, 28, 240), 12.0f);
            dl->AddRect(c0, c1, IM_COL32(226, 36, 48, 245), 12.0f, 0, 2.2f);
            dl->AddText(nullptr, 28.0f, {c0.x + 26.0f, c0.y + 20.0f}, IM_COL32(255, 196, 82, 255), "WRECK COMPLETE!");
            dl->AddText(nullptr, 15.0f, {c0.x + 26.0f, c0.y + 56.0f}, IM_COL32(170, 192, 220, 240),
                "FINAL SCORE — DISTANCE FROM STARTING LINE:");
            std::snprintf(buf, sizeof(buf), "%.1f METERS", std::max(0.0f, pos.z));
            dl->AddText(nullptr, 42.0f, {c0.x + 26.0f, c0.y + 78.0f}, IM_COL32(255, 255, 255, 255), buf);
            std::snprintf(buf, sizeof(buf), "Machine: %s %s   |   Impact: %.0f km/h", m.maker, m.name, impact_speed_kmh);
            dl->AddText(nullptr, 16.0f, {c0.x + 26.0f, c0.y + 136.0f}, IM_COL32(222, 232, 246, 240), buf);
            std::snprintf(buf, sizeof(buf), "Crash Slide: %.1f m   |   Havoc Wrecks: %d   |   Near Misses: %d",
                std::max(0.0f, pos.z - crash_start_z), wrecks, near_misses);
            dl->AddText(nullptr, 16.0f, {c0.x + 26.0f, c0.y + 162.0f}, IM_COL32(222, 232, 246, 240), buf);
            std::snprintf(buf, sizeof(buf), "Session Best: %.1f m", best_distance);
            dl->AddText(nullptr, 18.0f, {c0.x + 26.0f, c0.y + 194.0f}, IM_COL32(108, 224, 164, 255), buf);
            dl->AddText(nullptr, 16.0f, {c0.x + 26.0f, c0.y + 242.0f}, IM_COL32(255, 212, 112, 255),
                "R / Enter: Retry Same Car    |    C: Pick Another Machine");
            dl->AddText(nullptr, 15.0f, {c0.x + 26.0f, c0.y + 272.0f}, IM_COL32(190, 205, 225, 230),
                "Esc / F7: Return to Ridge Racer 2");
        }
    }
};

inline Game &state() {
    static Game g;
    return g;
}

} // namespace detail

inline bool active() {
    return detail::state().open;
}

inline void open() {
    detail::state().open_car_select();
}

inline void close() {
    detail::state().open = false;
}

// Steps physics & renders one frame. Returns false when the player presses Esc/F7 to exit.
inline bool frame() {
    auto &g = detail::state();
    if (!g.open) return false;

    const auto now = std::chrono::steady_clock::now();
    float real_dt = g.has_tick ? std::chrono::duration<float>(now - g.last_tick).count() : (1.0f / 60.0f);
    g.last_tick = now;
    g.has_tick = true;
    real_dt = std::clamp(real_dt, 0.001f, 0.05f);

    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_F7, false)) {
        g.open = false;
        return false;
    }

    g.step(real_dt);
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    g.render(ImGui::GetForegroundDrawList(), size.x, size.y);
    return true;
}

} // namespace mhp3rd::ui::crash_havoc
