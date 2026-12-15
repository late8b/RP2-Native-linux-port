#include "gpu/ui_textures.hpp"

#include "fonts/game_font.hpp"
#include "gpu/mmpx.hpp"
#include "gpu/texture_decode.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace mhp3rd::gpu::ui {
namespace {

// Hybrid edge-directed HD 2x upscaler: combines MMPX edge/curve reconstruction
// (turning low-res car decals, sponsor lettering, numbers, headlights, and
// taillights into crisp, anti-aliased high-resolution detail) with alpha-aware
// Catmull-Rom bicubic (keeping smooth metallic paint gradients band-free),
// followed by a clamped zero-halo CAS sharpening pass.
void smooth_hd_2x(const std::uint32_t *src, std::uint32_t width, std::uint32_t height, std::vector<std::uint32_t> &out) {
    out.resize(static_cast<std::size_t>(width) * 2u * static_cast<std::size_t>(height) * 2u);
    if (width == 0u || height == 0u) return;

    std::vector<std::uint32_t> mmpx_out;
    mmpx_2x(src, width, height, mmpx_out);

    // Catmull-Rom weights for t = 0.25 and t = 0.75 (exact half-texel child centers).
    static constexpr float kW25[4] = {-0.0703125f, 0.8671875f, 0.2265625f, -0.0234375f};
    static constexpr float kW75[4] = {-0.0234375f, 0.2265625f, 0.8671875f, -0.0703125f};

    const int w = static_cast<int>(width);
    const int h = static_cast<int>(height);
    const std::size_t dst_stride = static_cast<std::size_t>(width) * 2u;

    const auto load = [&](int x, int y, float &r, float &g, float &b, float &a) {
        x = std::clamp(x, 0, w - 1);
        y = std::clamp(y, 0, h - 1);
        const std::uint32_t p = src[static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)];
        r = static_cast<float>(p & 0xFFu);
        g = static_cast<float>((p >> 8u) & 0xFFu);
        b = static_cast<float>((p >> 16u) & 0xFFu);
        a = static_cast<float>((p >> 24u) & 0xFFu);
    };

    const auto sample_at = [&](int ix, int iy, const float wx[4], const float wy[4], std::uint32_t mmpx_px) -> std::uint32_t {
        // Premultiplied RGB accumulation prevents dark/colored fringe bleeding at alpha cutouts.
        float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
        float min_r = 255.0f, max_r = 0.0f;
        float min_g = 255.0f, max_g = 0.0f;
        float min_b = 255.0f, max_b = 0.0f;
        float min_a = 255.0f, max_a = 0.0f;
        bool has_opaque = false;

        for (int dy = -1; dy <= 2; ++dy) {
            const float cy = wy[dy + 1];
            for (int dx = -1; dx <= 2; ++dx) {
                float r, g, b, a;
                load(ix + dx, iy + dy, r, g, b, a);
                const float wt = wx[dx + 1] * cy;
                const float af = a * (1.0f / 255.0f);
                pr += (r * af) * wt;
                pg += (g * af) * wt;
                pb += (b * af) * wt;
                pa += a * wt;
                // Track 2x2 inner neighborhood bounds for anti-ringing clamp & edge detection.
                if (dx >= 0 && dx <= 1 && dy >= 0 && dy <= 1) {
                    min_a = std::min(min_a, a);
                    max_a = std::max(max_a, a);
                    if (a > 0.0f) {
                        min_r = std::min(min_r, r);
                        max_r = std::max(max_r, r);
                        min_g = std::min(min_g, g);
                        max_g = std::max(max_g, g);
                        min_b = std::min(min_b, b);
                        max_b = std::max(max_b, b);
                        has_opaque = true;
                    }
                }
            }
        }
        const float out_a = std::clamp(pa, min_a, max_a);
        if (out_a <= 0.5f || !has_opaque) return 0u;
        const float inv_a = 255.0f / out_a;
        float out_r = std::clamp(pr * inv_a, min_r, max_r);
        float out_g = std::clamp(pg * inv_a, min_g, max_g);
        float out_b = std::clamp(pb * inv_a, min_b, max_b);

        // Blend MMPX edge reconstruction strongly on high-contrast decal/letter/light edges
        // while keeping low-contrast smooth car paint gradients silky smooth.
        const float mr = static_cast<float>(mmpx_px & 0xFFu);
        const float mg = static_cast<float>((mmpx_px >> 8u) & 0xFFu);
        const float mb = static_cast<float>((mmpx_px >> 16u) & 0xFFu);
        const float ma = static_cast<float>((mmpx_px >> 24u) & 0xFFu);
        const float contrast = std::max({max_r - min_r, max_g - min_g, max_b - min_b}) * (1.0f / 255.0f);
        const float edge_w = (ma > 16.0f) ? (0.86f * std::clamp((contrast - 0.06f) * 4.5f, 0.0f, 1.0f)) : 0.0f;
        out_r = out_r + (mr - out_r) * edge_w;
        out_g = out_g + (mg - out_g) * edge_w;
        out_b = out_b + (mb - out_b) * edge_w;
        const float final_a = (max_a - min_a > 64.0f) ? (out_a + (ma - out_a) * 0.65f) : out_a;

        return (static_cast<std::uint32_t>(std::lround(std::clamp(final_a, 0.0f, 255.0f))) << 24u) |
            (static_cast<std::uint32_t>(std::lround(std::clamp(out_b, 0.0f, 255.0f))) << 16u) |
            (static_cast<std::uint32_t>(std::lround(std::clamp(out_g, 0.0f, 255.0f))) << 8u) |
            static_cast<std::uint32_t>(std::lround(std::clamp(out_r, 0.0f, 255.0f)));
    };

    for (int y = 0; y < h; ++y) {
        const std::size_t row0 = static_cast<std::size_t>(y * 2) * dst_stride;
        const std::size_t row1 = row0 + dst_stride;
        for (int x = 0; x < w; ++x) {
            const std::size_t col = static_cast<std::size_t>(x * 2);
            // Child (2x, 2y) sits at (x - 0.25, y - 0.25) -> t = 0.75 from (x - 1, y - 1).
            out[row0 + col] = sample_at(x - 1, y - 1, kW75, kW75, mmpx_out[row0 + col]);
            // Child (2x+1, 2y) sits at (x + 0.25, y - 0.25) -> tx = 0.25 from x, ty = 0.75 from y - 1.
            out[row0 + col + 1u] = sample_at(x, y - 1, kW25, kW75, mmpx_out[row0 + col + 1u]);
            // Child (2x, 2y+1) sits at (x - 0.25, y + 0.25) -> tx = 0.75 from x - 1, ty = 0.25 from y.
            out[row1 + col] = sample_at(x - 1, y, kW75, kW25, mmpx_out[row1 + col]);
            // Child (2x+1, 2y+1) sits at (x + 0.25, y + 0.25) -> t = 0.25 from (x, y).
            out[row1 + col + 1u] = sample_at(x, y, kW25, kW25, mmpx_out[row1 + col + 1u]);
        }
    }

    // Edge-directed contrast-adaptive sharpening pass (CAS-style, zero halos):
    // restores crisp lettering and logos on car decals and signage after bicubic upscaling.
    const int dw = w * 2;
    const int dh = h * 2;
    if (dw >= 16 && dh >= 16) {
        std::vector<std::uint32_t> sharp(out.size());
        const auto unpack = [&](int x, int y, float &r, float &g, float &b, float &a) {
            x = std::clamp(x, 0, dw - 1);
            y = std::clamp(y, 0, dh - 1);
            const std::uint32_t p = out[static_cast<std::size_t>(y) * dst_stride + static_cast<std::size_t>(x)];
            r = static_cast<float>(p & 0xFFu);
            g = static_cast<float>((p >> 8u) & 0xFFu);
            b = static_cast<float>((p >> 16u) & 0xFFu);
            a = static_cast<float>((p >> 24u) & 0xFFu);
        };
        for (int y = 0; y < dh; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * dst_stride;
            for (int x = 0; x < dw; ++x) {
                float cr, cg, cb, ca;
                unpack(x, y, cr, cg, cb, ca);
                if (ca <= 1.0f) {
                    sharp[row + static_cast<std::size_t>(x)] = out[row + static_cast<std::size_t>(x)];
                    continue;
                }
                float nr, ng, nb, na, sr, sg, sb, sa, wr, wg, wb, wa, er, eg, eb, ea;
                unpack(x, y - 1, nr, ng, nb, na);
                unpack(x, y + 1, sr, sg, sb, sa);
                unpack(x - 1, y, wr, wg, wb, wa);
                unpack(x + 1, y, er, eg, eb, ea);
                // Only sharpen opaque neighbors so alpha edges stay clean.
                const float wn = na > 16.0f ? 1.0f : 0.0f;
                const float ws = sa > 16.0f ? 1.0f : 0.0f;
                const float ww = wa > 16.0f ? 1.0f : 0.0f;
                const float we = ea > 16.0f ? 1.0f : 0.0f;
                const float wsum = wn + ws + ww + we;
                if (wsum < 2.0f) {
                    sharp[row + static_cast<std::size_t>(x)] = out[row + static_cast<std::size_t>(x)];
                    continue;
                }
                const float inv_w = 1.0f / wsum;
                const float avgr = (nr * wn + sr * ws + wr * ww + er * we) * inv_w;
                const float avgg = (ng * wn + sg * ws + wg * ww + eg * we) * inv_w;
                const float avgb = (nb * wn + sb * ws + wb * ww + eb * we) * inv_w;
                // Compute local contrast bounds for strict anti-ringing clamp.
                const float minr = std::min(cr, std::min(std::min(wn > 0 ? nr : cr, ws > 0 ? sr : cr),
                                                    std::min(ww > 0 ? wr : cr, we > 0 ? er : cr)));
                const float maxr = std::max(cr, std::max(std::max(wn > 0 ? nr : cr, ws > 0 ? sr : cr),
                                                    std::max(ww > 0 ? wr : cr, we > 0 ? er : cr)));
                const float ming = std::min(cg, std::min(std::min(wn > 0 ? ng : cg, ws > 0 ? sg : cg),
                                                    std::min(ww > 0 ? wg : cg, we > 0 ? eg : cg)));
                const float maxg = std::max(cg, std::max(std::max(wn > 0 ? ng : cg, ws > 0 ? sg : cg),
                                                    std::max(ww > 0 ? wg : cg, we > 0 ? eg : cg)));
                const float minb = std::min(cb, std::min(std::min(wn > 0 ? nb : cb, ws > 0 ? sb : cb),
                                                    std::min(ww > 0 ? wb : cb, we > 0 ? eb : cb)));
                const float maxb = std::max(cb, std::max(std::max(wn > 0 ? nb : cb, ws > 0 ? sb : cb),
                                                    std::max(ww > 0 ? wb : cb, we > 0 ? eb : cb)));
                // Contrast-adaptive strength: strong on decal edges, gentle on smooth paint gradients.
                const float contrast = std::max({maxr - minr, maxg - ming, maxb - minb}) * (1.0f / 255.0f);
                const float gain = 0.28f + 0.58f * std::clamp((contrast - 0.04f) * 3.2f, 0.0f, 1.0f);
                const float or_ = std::clamp(cr + (cr - avgr) * gain, minr, maxr);
                const float og = std::clamp(cg + (cg - avgg) * gain, ming, maxg);
                const float ob = std::clamp(cb + (cb - avgb) * gain, minb, maxb);
                sharp[row + static_cast<std::size_t>(x)] =
                    (static_cast<std::uint32_t>(std::lround(ca)) << 24u) |
                    (static_cast<std::uint32_t>(std::lround(ob)) << 16u) |
                    (static_cast<std::uint32_t>(std::lround(og)) << 8u) |
                    static_cast<std::uint32_t>(std::lround(or_));
            }
        }
        out.swap(sharp);
    }
}

// A page's texels in rows, one ink value (the palette index) per texel: the
// game keeps its pages swizzled, which decoding a copy undoes.
bool page_indices(const GuestMemory &memory, const TextureState &texture, std::vector<std::uint8_t> &indices) {
    TextureSnapshot snapshot;
    if (!snapshot_texture(memory, texture, snapshot)) return false;
    std::vector<std::uint32_t> colours;
    if (!decode_snapshot(snapshot, colours)) return false;
    const std::uint32_t width = texture.width, height = texture.height;
    if (snapshot.texels.size() < static_cast<std::size_t>(snapshot.row_bytes) * height) return false;
    indices.resize(static_cast<std::size_t>(width) * height);
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint8_t byte = snapshot.texels[static_cast<std::size_t>(y) * snapshot.row_bytes + x / 2u];
            indices[static_cast<std::size_t>(y) * width + x] =
                (x & 1u) != 0u ? static_cast<std::uint8_t>(byte >> 4u) : static_cast<std::uint8_t>(byte & 0x0Fu);
        }
    return true;
}

// The page's sixteen colours, through the decoder itself: a 16x1 CLUT4
// picture of the indices 0..15 with the page's palette.
bool palette_of(const GuestMemory &memory, const TextureState &texture, std::array<std::uint32_t, 16> &palette) {
    TextureSnapshot snapshot;
    if (!snapshot_texture(memory, texture, snapshot)) return false;
    snapshot.texture.width = 16u;
    snapshot.texture.height = 1u;
    snapshot.texture.buffer_width = 16u;
    snapshot.texture.swizzled = false;
    snapshot.row_bytes = 8u;
    snapshot.texels = {0x10u, 0x32u, 0x54u, 0x76u, 0x98u, 0xBAu, 0xDCu, 0xFEu};
    std::vector<std::uint32_t> colours;
    if (!decode_snapshot(snapshot, colours) || colours.size() < 16u) return false;
    std::copy_n(colours.begin(), 16u, palette.begin());
    return true;
}

} // namespace

bool is_glyph_page(const TextureState &texture) {
    const std::uint32_t atlas = fonts::game_atlas();
    if (atlas == 0u || texture.format != TextureFormat::Clut4 || texture.width != 256u || texture.height != 256u ||
        texture.buffer_width != 256u)
        return false;
    const std::uint32_t first = atlas + kAtlasPages;
    if (texture.address < first) return false;
    const std::uint32_t offset = texture.address - first;
    return offset % kAtlasPageBytes == 0u && offset / kAtlasPageBytes < kAtlasPageCount;
}

bool glyph_page(const GuestMemory &memory, const TextureState &texture, int scale, std::vector<std::uint32_t> &out,
    GlyphPageReport &report) {
    report = {};
    if (!is_glyph_page(texture) || scale < 2) return false;
    const std::uint32_t atlas = fonts::game_atlas();
    const std::uint32_t page = (texture.address - atlas - kAtlasPages) / kAtlasPageBytes;
    std::array<std::uint32_t, 16> palette{};
    std::vector<std::uint8_t> indices;
    if (!memory.contains(atlas + kCodeToCell, kCodeToCellEntries * 2u) || !palette_of(memory, texture, palette) ||
        !page_indices(memory, texture, indices))
        return false;
    const auto index_at = [&](std::uint32_t x, std::uint32_t y) { return indices[y * 256u + x]; };

    // Which character is in each cell of this page.
    std::array<std::uint32_t, kCellsPerPage> codes{};
    codes.fill(~0u);
    for (std::uint32_t code = 0; code < kCodeToCellEntries; ++code) {
        const std::uint32_t cell = memory.load16(atlas + kCodeToCell + code * 2u);
        if (cell != 0xFFFFu && cell / kCellsPerPage == page) codes[cell % kCellsPerPage] = code;
    }

    const auto size = static_cast<std::uint32_t>(scale);
    const std::uint32_t side = 256u * size;
    out.assign(static_cast<std::size_t>(side) * side, 0u);
    // Everything as it is, texel for texel, then the known cells drawn again.
    for (std::uint32_t y = 0; y < 256u; ++y)
        for (std::uint32_t x = 0; x < 256u; ++x) {
            const std::uint32_t colour = palette[index_at(x, y)];
            for (std::uint32_t dy = 0; dy < size; ++dy)
                std::fill_n(out.begin() +
                        static_cast<std::ptrdiff_t>(
                            (static_cast<std::size_t>(y) * size + dy) * side + static_cast<std::size_t>(x) * size),
                    size, colour);
        }
    for (std::uint32_t cell = 0; cell < kCellsPerPage; ++cell) {
        if (codes[cell] == ~0u) continue;
        ++report.cells;
        const std::uint32_t left = cell % kCellsPerRow * kCellWidth;
        const std::uint32_t top = cell / kCellsPerRow * kCellPitch;
        // The cell must hold what the noted passes give at scale 1; one that
        // does not (drawn before the passes were noted, or by other code) keeps
        // the game's texels.
        const std::vector<std::uint8_t> check = fonts::glyph_cell(codes[cell], 1);
        if (check.empty()) continue;
        bool same = true;
        for (std::uint32_t y = 0; y < kCellWidth && same; ++y)
            for (std::uint32_t x = 0; x < kCellWidth && same; ++x)
                same = check[y * kCellWidth + x] == index_at(left + x, top + y);
        if (!same) {
            ++report.mismatched;
            continue;
        }
        const std::vector<std::uint8_t> ink = fonts::glyph_cell(codes[cell], scale);
        const std::uint32_t cell_side = kCellWidth * size;
        for (std::uint32_t y = 0; y < cell_side; ++y)
            for (std::uint32_t x = 0; x < cell_side; ++x)
                out[(static_cast<std::size_t>(top) * size + y) * side + static_cast<std::size_t>(left) * size + x] =
                    palette[ink[static_cast<std::size_t>(y) * cell_side + x]];
        ++report.redrawn;
    }
    // A page that is not what it was traced to be is left alone.
    return report.mismatched * 4u <= report.cells;
}

Upscaler::~Upscaler() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

bool Upscaler::submit(
    std::uint64_t key, const GuestMemory &memory, const TextureState &texture, std::uint32_t doublings) {
    auto job = std::make_shared<Job>();
    job->key = key;
    job->doublings = doublings;
    if (!snapshot_texture(memory, texture, job->snapshot)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (jobs_.count(key) != 0u) return true;
    // Copies made and never asked for again (a texture seen for a moment)
    // are dropped rather than kept.
    if (jobs_.size() >= 32u) std::erase_if(jobs_, [](const auto &entry) { return entry.second->done; });
    jobs_.emplace(key, job);
    queue_.push_back(std::move(job));
    if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    wake_.notify_one();
    return true;
}

bool Upscaler::pending(std::uint64_t key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return jobs_.count(key) != 0u;
}

std::size_t Upscaler::queued() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}

bool Upscaler::take(std::uint64_t key, std::vector<std::uint32_t> &pixels, std::uint32_t &width, std::uint32_t &height,
    double &milliseconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = jobs_.find(key);
    if (found == jobs_.end() || !found->second->done) return false;
    pixels = std::move(found->second->pixels);
    width = found->second->width;
    height = found->second->height;
    milliseconds = found->second->milliseconds;
    jobs_.erase(found);
    return true;
}

void Upscaler::run() {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        const auto start = std::chrono::steady_clock::now();
        std::vector<std::uint32_t> image, doubled;
        std::uint32_t width = job->snapshot.texture.width, height = job->snapshot.texture.height;
        if (decode_snapshot(job->snapshot, image) && !image.empty()) {
            for (std::uint32_t i = 0; i < job->doublings; ++i) {
                smooth_hd_2x(image.data(), width, height, doubled);
                image.swap(doubled);
                width *= 2u;
                height *= 2u;
            }
        } else {
            image.clear();
        }
        const double milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::lock_guard<std::mutex> lock(mutex_);
        job->pixels = std::move(image);
        job->width = width;
        job->height = height;
        job->milliseconds = milliseconds;
        job->done = true;
    }
}

} // namespace mhp3rd::gpu::ui
