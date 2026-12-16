#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace dst::anim_interp {

// Exact DST binary animation structures (verified from macOS x86_64 dontstarve_steam).
struct DstAnimElement {
    uint32_t layer_hash;    // +0x00
    uint32_t pad_04;        // +0x04
    const char* layer_str;  // +0x08
    uint32_t symbol_hash;   // +0x10
    uint32_t pad_14;        // +0x14
    const char* symbol_str; // +0x18
    uint32_t frame_num;     // +0x20
    uint16_t m_a;           // +0x24 -> M[0][0]
    uint16_t m_b;           // +0x26 -> M[1][0]
    uint16_t m_c;           // +0x28 -> M[0][1]
    uint16_t m_d;           // +0x2A -> M[1][1]
    uint16_t tx;            // +0x2C -> M[0][3]
    uint16_t ty;            // +0x2E -> M[1][3]
};

struct DstAnimFrame {
    float bbox_min_x;            // +0x00
    float bbox_min_y;            // +0x04
    uint32_t pad_08;             // +0x08
    float bbox_max_x;            // +0x0C
    float bbox_max_y;            // +0x10
    uint32_t pad_14;             // +0x14
    const DstAnimElement* elems; // +0x18
    uint32_t num_elems;          // +0x20
    uint32_t pad_24;             // +0x24
};

struct DstAnimation {
    void* bank_or_pad;          // +0x00
    const DstAnimFrame* frames; // +0x08 (stride 0x28)
    float fps;                  // +0x10
    uint8_t pad_14[0x24];       // +0x14..0x37
    uint32_t num_frames;        // +0x38
    uint32_t pad_3c;            // +0x3C
    float duration;             // +0x40
};

#if INTPTR_MAX == INT64_MAX
static_assert(sizeof(DstAnimElement) == 0x30, "DstAnimElement size must be 0x30");
static_assert(offsetof(DstAnimElement, symbol_hash) == 0x10, "symbol_hash offset");
static_assert(offsetof(DstAnimElement, frame_num) == 0x20, "frame_num offset");
static_assert(offsetof(DstAnimElement, m_a) == 0x24, "m_a offset");
static_assert(offsetof(DstAnimElement, ty) == 0x2E, "ty offset");
static_assert(sizeof(DstAnimFrame) == 0x28, "DstAnimFrame size must be 0x28");
static_assert(offsetof(DstAnimFrame, elems) == 0x18, "elems offset");
static_assert(offsetof(DstAnimFrame, num_elems) == 0x20, "num_elems offset");
static_assert(offsetof(DstAnimation, frames) == 0x08, "frames offset");
static_assert(offsetof(DstAnimation, fps) == 0x10, "fps offset");
static_assert(offsetof(DstAnimation, num_frames) == 0x38, "num_frames offset");
static_assert(offsetof(DstAnimation, duration) == 0x40, "duration offset");
#endif

// Unpacks DST IEEE-754 half-float matching RenderAnimFrame (flushes exp==0 / subnormals to 0).
inline float HalfToFloat(uint16_t h) {
    if ((h & 0x7c00u) == 0u) {
        return 0.0f;
    }
    const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
    const uint32_t exp_mant = static_cast<uint32_t>(h & 0x7fffu);
    const uint32_t bits = sign | ((exp_mant << 13) + 0x38000000u);
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

// Packs float32 -> DST IEEE-754 half-float (round-to-nearest-even, flushes NaN/subnormals to 0, clamps overflow to +-65504).
inline uint16_t FloatToHalf(float x) {
    uint32_t bits = 0;
    std::memcpy(&bits, &x, sizeof(bits));

    if ((bits & 0x7fffffffu) > 0x7f800000u) {
        return 0u; // NaN -> 0
    }

    const uint32_t sign = (bits >> 16) & 0x8000u;
    int32_t exp = static_cast<int32_t>((bits >> 23) & 0xffu) - 127;
    const uint32_t mant = bits & 0x7fffffu;

    if (exp < -14) {
        return 0u; // Flush zero and subnormals to 0 (matches HalfToFloat)
    }
    if (exp > 15) {
        return static_cast<uint16_t>(sign | 0x7bffu);
    }

    uint32_t hmant = mant >> 13;
    const uint32_t rem = mant & 0x1fffu;
    if (rem > 0x1000u || (rem == 0x1000u && (hmant & 1u) != 0u)) {
        ++hmant;
        if (hmant >= 0x400u) {
            hmant = 0u;
            ++exp;
            if (exp > 15) {
                return static_cast<uint16_t>(sign | 0x7bffu);
            }
        }
    }

    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp + 15) << 10) | hmant);
}

struct FramePair {
    uint32_t idx0 = 0;
    uint32_t idx1 = 0;
    float frac = 0.0f;
    bool should_interp = false;
};

// Matches Animation::GetFrameIndex (eps = 0.001f) while returning next frame & interpolation fraction.
inline FramePair ComputeFramePair(uint32_t num_frames, float fps, int mode, float time) {
    FramePair fp{};
    if (num_frames <= 1u) {
        return fp;
    }

    constexpr float kFrameEps = 0.001f;
    const uint32_t last = num_frames - 1u;

    if (mode == 0 || mode == 1) {
        if (time < 0.0f || fps <= 0.0f || !std::isfinite(time) || !std::isfinite(fps)) {
            return fp;
        }
        const float raw_f = (time + kFrameEps) * fps;
        const uint32_t raw_i = static_cast<uint32_t>(raw_f);
        if (mode == 0) {
            fp.idx0 = std::min(raw_i, last);
            if (fp.idx0 >= last) {
                fp.idx1 = last;
                fp.frac = 0.0f;
            } else {
                fp.idx1 = fp.idx0 + 1u;
                fp.frac = std::clamp(time * fps - static_cast<float>(raw_i), 0.0f, 1.0f);
            }
        } else {
            fp.idx0 = raw_i % num_frames;
            fp.idx1 = (fp.idx0 + 1u) % num_frames;
            fp.frac = std::clamp(time * fps - static_cast<float>(raw_i), 0.0f, 1.0f);
        }
    } else if (mode == 2) {
        if (!std::isfinite(time)) {
            return fp;
        }
        const float clamped_t = std::clamp(time, 0.0f, 1.0f);
        const float exact_f = clamped_t * static_cast<float>(last);
        fp.idx0 = std::min(static_cast<uint32_t>(exact_f), last);
        fp.idx1 = std::min(fp.idx0 + 1u, last);
        if (fp.idx0 == fp.idx1) {
            fp.frac = 0.0f;
        } else {
            fp.frac = std::clamp(exact_f - static_cast<float>(fp.idx0), 0.0f, 1.0f);
        }
    } else {
        return fp;
    }

    fp.should_interp = (fp.idx0 != fp.idx1 && fp.frac > 0.002f && fp.frac < 0.998f);
    return fp;
}

inline float ClampSimAccumToSubtick(float raw_accum, float tick_dt) {
    if (!std::isfinite(raw_accum) || !std::isfinite(tick_dt) || raw_accum <= 0.0f || tick_dt <= 0.002f) {
        return 0.0f;
    }
    const float max_sub = std::max(0.0f, tick_dt - 0.0012f);
    return std::min(raw_accum, max_sub);
}

// Phase-locked sub-tick accumulator tracking render-frame phase in [0, tick_dt).
class SubtickClock {
public:
    void OnSimTick(uint64_t render_frame, float tick_dt) {
        if (std::isfinite(tick_dt) && tick_dt >= 0.001f && tick_dt <= 0.25f) {
            tick_dt_ = tick_dt;
        }
        if (render_frame == last_sim_render_frame_ && has_sim_tick_) {
            return; // Deduplicate multiple entity updates belonging to the same sim tick.
        }
        if (!has_sim_tick_ || paused_) {
            has_sim_tick_ = true;
            first_tick_after_reset_ = true;
            paused_ = false;
            phase_ = 0.0f;
        }
        last_sim_render_frame_ = render_frame;
    }

    float OnRenderFrame(uint64_t render_frame, float wall_dt, float time_scale = 1.0f) {
        if (render_frame == last_update_render_frame_) {
            return current_subtick_;
        }
        last_update_render_frame_ = render_frame;

        if (!std::isfinite(wall_dt) || wall_dt < 0.0f) {
            wall_dt = 0.0f;
        } else if (wall_dt > 0.1f) {
            wall_dt = 0.1f;
        }
        if (!std::isfinite(time_scale)) {
            time_scale = 1.0f;
        }
        const float scaled_dt = wall_dt * std::clamp(time_scale, 0.0f, 10.0f);

        if (!has_sim_tick_) {
            current_subtick_ = 0.0f;
            return 0.0f;
        }

        if (render_frame == last_sim_render_frame_) {
            if (first_tick_after_reset_) {
                phase_ = 0.0f;
                first_tick_after_reset_ = false;
            } else {
                const float next_phase = phase_ + scaled_dt;
                if (next_phase >= tick_dt_) {
                    phase_ = std::fmod(next_phase, tick_dt_);
                } else {
                    phase_ = 0.0f;
                }
            }
            elapsed_since_sim_tick_ = phase_;
        } else {
            elapsed_since_sim_tick_ += scaled_dt;
            phase_ = std::min(phase_ + scaled_dt, tick_dt_ * 0.95f);
        }

        if (elapsed_since_sim_tick_ > tick_dt_ * 2.5f) {
            paused_ = true;
            phase_ = 0.0f;
            current_subtick_ = 0.0f;
            return 0.0f;
        }

        current_subtick_ = std::min(phase_, tick_dt_ * 0.95f);
        return current_subtick_;
    }

    float CurrentSubtick() const { return current_subtick_; }

private:
    float tick_dt_ = 1.0f / 30.0f;
    float phase_ = 0.0f;
    float elapsed_since_sim_tick_ = 0.0f;
    float current_subtick_ = 0.0f;
    uint64_t last_sim_render_frame_ = (std::numeric_limits<uint64_t>::max)();
    uint64_t last_update_render_frame_ = (std::numeric_limits<uint64_t>::max)();
    bool has_sim_tick_ = false;
    bool first_tick_after_reset_ = false;
    bool paused_ = false;
};

// Fixed-size, zero-alloc-per-frame open-addressed table recording active AnimInstance
// pointers observed advancing during the current 30 Hz sim tick.
class ActiveAnimTable {
public:
    static constexpr size_t kCapacity = 16384;
    static constexpr size_t kMaxProbe = 16;

    ActiveAnimTable() : entries_(kCapacity) {}

    void Record(uintptr_t key, uint32_t sim_tick_seq, float delta_mult) {
        if (key == 0 || sim_tick_seq == 0) return;
        const size_t base = HashKey(key);
        size_t reusable = kCapacity;
        for (size_t i = 0; i < kMaxProbe; ++i) {
            const size_t slot = (base + i) & (kCapacity - 1u);
            Entry& e = entries_[slot];
            if (e.key == key) {
                e.sim_tick_seq = sim_tick_seq;
                e.delta_mult = delta_mult;
                return;
            }
            if (reusable == kCapacity && (e.key == 0 || e.sim_tick_seq != sim_tick_seq)) {
                reusable = slot;
            }
        }
        if (reusable != kCapacity) {
            entries_[reusable] = {key, sim_tick_seq, delta_mult};
        }
    }

    bool Lookup(uintptr_t key, uint32_t sim_tick_seq, float& out_delta_mult) const {
        if (key == 0 || sim_tick_seq == 0) return false;
        const size_t base = HashKey(key);
        for (size_t i = 0; i < kMaxProbe; ++i) {
            const size_t slot = (base + i) & (kCapacity - 1u);
            const Entry& e = entries_[slot];
            if (e.key == key && e.sim_tick_seq == sim_tick_seq) {
                out_delta_mult = e.delta_mult;
                return true;
            }
        }
        return false;
    }

private:
    struct Entry {
        uintptr_t key = 0;
        uint32_t sim_tick_seq = 0;
        float delta_mult = 0.0f;
    };

    static size_t HashKey(uintptr_t key) {
        const uint64_t x = static_cast<uint64_t>(key) >> 4;
        return static_cast<size_t>((x * 11400714819323198485ULL) >> 50) & (kCapacity - 1u);
    }

    std::vector<Entry> entries_;
};

// 2D affine Polar/TRS interpolation with reflection & jump snap guards.
inline void InterpolateElement2D(const DstAnimElement& e0,
                                 const DstAnimElement& e1,
                                 float frac,
                                 DstAnimElement& out,
                                 bool* out_snapped) {
    if (out_snapped) *out_snapped = false;
    out = e0;

    const float a0 = HalfToFloat(e0.m_a);
    const float b0 = HalfToFloat(e0.m_b);
    const float c0 = HalfToFloat(e0.m_c);
    const float d0 = HalfToFloat(e0.m_d);
    const float tx0 = HalfToFloat(e0.tx);
    const float ty0 = HalfToFloat(e0.ty);

    const float a1 = HalfToFloat(e1.m_a);
    const float b1 = HalfToFloat(e1.m_b);
    const float c1 = HalfToFloat(e1.m_c);
    const float d1 = HalfToFloat(e1.m_d);
    const float tx1 = HalfToFloat(e1.tx);
    const float ty1 = HalfToFloat(e1.ty);

    const float dtx = tx1 - tx0;
    const float dty = ty1 - ty0;
    if (dtx * dtx + dty * dty > 160.0f * 160.0f) {
        if (out_snapped) *out_snapped = true;
        return;
    }

    const float det0 = a0 * d0 - b0 * c0;
    const float det1 = a1 * d1 - b1 * c1;
    const float lerp_tx = tx0 + frac * dtx;
    const float lerp_ty = ty0 + frac * dty;

    if (std::fabs(det0) < 1e-6f || std::fabs(det1) < 1e-6f) {
        out.m_a = FloatToHalf(a0 + frac * (a1 - a0));
        out.m_b = FloatToHalf(b0 + frac * (b1 - b0));
        out.m_c = FloatToHalf(c0 + frac * (c1 - c0));
        out.m_d = FloatToHalf(d0 + frac * (d1 - d0));
        out.tx = FloatToHalf(lerp_tx);
        out.ty = FloatToHalf(lerp_ty);
        return;
    }

    const bool mirror0 = det0 < 0.0f;
    const bool mirror1 = det1 < 0.0f;
    if (mirror0 != mirror1) {
        if (out_snapped) *out_snapped = true;
        return;
    }

    const float c0p = mirror0 ? -c0 : c0;
    const float d0p = mirror0 ? -d0 : d0;
    const float c1p = mirror1 ? -c1 : c1;
    const float d1p = mirror1 ? -d1 : d1;

    const float trace0 = a0 + d0p;
    const float skew0 = b0 - c0p;
    const float trace1 = a1 + d1p;
    const float skew1 = b1 - c1p;

    if (trace0 * trace0 + skew0 * skew0 < 1e-10f ||
        trace1 * trace1 + skew1 * skew1 < 1e-10f) {
        out.m_a = FloatToHalf(a0 + frac * (a1 - a0));
        out.m_b = FloatToHalf(b0 + frac * (b1 - b0));
        out.m_c = FloatToHalf(c0 + frac * (c1 - c0));
        out.m_d = FloatToHalf(d0 + frac * (d1 - d0));
        out.tx = FloatToHalf(lerp_tx);
        out.ty = FloatToHalf(lerp_ty);
        return;
    }

    constexpr float kPi = 3.14159265358979323846f;
    const float theta0 = std::atan2(skew0, trace0);
    const float theta1 = std::atan2(skew1, trace1);
    float dtheta = theta1 - theta0;
    while (dtheta > kPi) dtheta -= 2.0f * kPi;
    while (dtheta < -kPi) dtheta += 2.0f * kPi;

    if (std::fabs(dtheta) > 1.75f) {
        if (out_snapped) *out_snapped = true;
        return;
    }

    const float cth0 = std::cos(theta0);
    const float sth0 = std::sin(theta0);
    const float s0_00 = cth0 * a0 + sth0 * b0;
    const float s0_01 = cth0 * c0p + sth0 * d0p;
    const float s0_10 = -sth0 * a0 + cth0 * b0;
    const float s0_11 = -sth0 * c0p + cth0 * d0p;

    const float cth1 = std::cos(theta1);
    const float sth1 = std::sin(theta1);
    const float s1_00 = cth1 * a1 + sth1 * b1;
    const float s1_01 = cth1 * c1p + sth1 * d1p;
    const float s1_10 = -sth1 * a1 + cth1 * b1;
    const float s1_11 = -sth1 * c1p + cth1 * d1p;

    const float s_00 = s0_00 + frac * (s1_00 - s0_00);
    const float s_01 = s0_01 + frac * (s1_01 - s0_01);
    const float s_10 = s0_10 + frac * (s1_10 - s0_10);
    const float s_11 = s0_11 + frac * (s1_11 - s0_11);

    const float theta = theta0 + frac * dtheta;
    const float cth = std::cos(theta);
    const float sth = std::sin(theta);

    const float out_a = cth * s_00 - sth * s_10;
    const float out_b = sth * s_00 + cth * s_10;
    float out_c = cth * s_01 - sth * s_11;
    float out_d = sth * s_01 + cth * s_11;
    if (mirror0) {
        out_c = -out_c;
        out_d = -out_d;
    }

    out.m_a = FloatToHalf(out_a);
    out.m_b = FloatToHalf(out_b);
    out.m_c = FloatToHalf(out_c);
    out.m_d = FloatToHalf(out_d);
    out.tx = FloatToHalf(lerp_tx);
    out.ty = FloatToHalf(lerp_ty);
}

inline void InterpolateFrameElements(const DstAnimFrame& f0,
                                     const DstAnimFrame& f1,
                                     float frac,
                                     DstAnimElement* out_elems,
                                     uint32_t* out_interp_count,
                                     uint32_t* out_snap_count) {
    if (out_interp_count) *out_interp_count = 0;
    if (out_snap_count) *out_snap_count = 0;
    if (!out_elems || f0.num_elems == 0 || !f0.elems) return;

    if (!f1.elems || f1.num_elems == 0) {
        std::memcpy(out_elems, f0.elems, static_cast<size_t>(f0.num_elems) * sizeof(DstAnimElement));
        return;
    }

    uint8_t stack_used[256] = {};
    std::vector<uint8_t> heap_used;
    uint8_t* used = stack_used;
    if (f1.num_elems > 256u) {
        heap_used.assign(f1.num_elems, 0u);
        used = heap_used.data();
    }

    // Track which elements already found an exact same-index match so adjacent
    // identical bones aren't stolen when a preceding element was inserted/reordered.
    uint8_t stack_matched[256] = {};
    std::vector<uint8_t> heap_matched;
    uint8_t* matched = stack_matched;
    if (f0.num_elems > 256u) {
        heap_matched.assign(f0.num_elems, 0u);
        matched = heap_matched.data();
    }

    uint32_t interp_count = 0;
    uint32_t snap_count = 0;

    // Pass 1: Fast positional match when layer, symbol, and atlas frame_num match at index i.
    for (uint32_t i = 0; i < f0.num_elems; ++i) {
        const DstAnimElement& e0 = f0.elems[i];
        if (i < f1.num_elems && !used[i]) {
            const DstAnimElement& e1 = f1.elems[i];
            if (e1.layer_hash == e0.layer_hash &&
                e1.symbol_hash == e0.symbol_hash &&
                e1.frame_num == e0.frame_num) {
                used[i] = 1u;
                matched[i] = 1u;
                bool snapped = false;
                InterpolateElement2D(e0, e1, frac, out_elems[i], &snapped);
                if (snapped) {
                    ++snap_count;
                } else {
                    ++interp_count;
                }
            }
        }
    }

    // Pass 2: Search remaining elements in f1 by (layer_hash, symbol_hash),
    // preferring matching frame_num first, then closest translation (tx, ty).
    for (uint32_t i = 0; i < f0.num_elems; ++i) {
        if (matched[i]) continue;
        const DstAnimElement& e0 = f0.elems[i];
        const float tx0 = HalfToFloat(e0.tx);
        const float ty0 = HalfToFloat(e0.ty);

        uint32_t best_j = UINT32_MAX;
        bool best_same_frame = false;
        float best_dist2 = (std::numeric_limits<float>::max)();

        for (uint32_t j = 0; j < f1.num_elems; ++j) {
            if (used[j]) continue;
            const DstAnimElement& e1 = f1.elems[j];
            if (e1.layer_hash != e0.layer_hash || e1.symbol_hash != e0.symbol_hash) {
                continue;
            }
            const bool same_frame = (e1.frame_num == e0.frame_num);
            if (best_same_frame && !same_frame) {
                continue;
            }
            const float dx = HalfToFloat(e1.tx) - tx0;
            const float dy = HalfToFloat(e1.ty) - ty0;
            const float dist2 = dx * dx + dy * dy;
            if (best_j == UINT32_MAX || (same_frame && !best_same_frame) || dist2 < best_dist2) {
                best_j = j;
                best_same_frame = same_frame;
                best_dist2 = dist2;
            }
        }

        if (best_j != UINT32_MAX) {
            used[best_j] = 1u;
            bool snapped = false;
            InterpolateElement2D(e0, f1.elems[best_j], frac, out_elems[i], &snapped);
            if (snapped) {
                ++snap_count;
            } else {
                ++interp_count;
            }
        } else {
            out_elems[i] = e0;
        }
    }

    if (out_interp_count) *out_interp_count = interp_count;
    if (out_snap_count) *out_snap_count = snap_count;
}

// -----------------------------------------------------------------------------
// Static (orig_anim, idx0, idx1) Precomputed Transition Cache (frac-independent)
// -----------------------------------------------------------------------------

enum class PrecompOp : uint8_t {
    Linear = 0, // Zero trig: covers degenerate / tiny-angle / pure-translation / pure-scale
    Polar  = 1, // Single sin/cos(theta0 + frac * dtheta)
};

struct PrecomputedElem {
    uint16_t index = 0;
    PrecompOp op = PrecompOp::Linear;
    uint8_t mirror = 0;
    float tx0 = 0.0f, dtx = 0.0f;
    float ty0 = 0.0f, dty = 0.0f;
    float p0 = 0.0f, p1 = 0.0f, p2 = 0.0f, p3 = 0.0f;
    float dp0 = 0.0f, dp1 = 0.0f, dp2 = 0.0f, dp3 = 0.0f;
    float theta0 = 0.0f, dtheta = 0.0f;
};

struct PrecomputedFramePair {
    uint32_t interp_count = 0;
    uint32_t snap_count = 0;
    std::vector<PrecomputedElem> moving;
};

inline void PrecomputeElementPair(uint16_t elem_index,
                                  const DstAnimElement& e0,
                                  const DstAnimElement& e1,
                                  PrecomputedFramePair& out) {
    // Fast skip for bit-identical static bones (zero runtime work).
    if (e0.m_a == e1.m_a && e0.m_b == e1.m_b &&
        e0.m_c == e1.m_c && e0.m_d == e1.m_d &&
        e0.tx == e1.tx && e0.ty == e1.ty) {
        ++out.interp_count;
        return;
    }

    const float a0 = HalfToFloat(e0.m_a);
    const float b0 = HalfToFloat(e0.m_b);
    const float c0 = HalfToFloat(e0.m_c);
    const float d0 = HalfToFloat(e0.m_d);
    const float tx0 = HalfToFloat(e0.tx);
    const float ty0 = HalfToFloat(e0.ty);

    const float a1 = HalfToFloat(e1.m_a);
    const float b1 = HalfToFloat(e1.m_b);
    const float c1 = HalfToFloat(e1.m_c);
    const float d1 = HalfToFloat(e1.m_d);
    const float tx1 = HalfToFloat(e1.tx);
    const float ty1 = HalfToFloat(e1.ty);

    const float dtx = tx1 - tx0;
    const float dty = ty1 - ty0;
    if (dtx * dtx + dty * dty > 160.0f * 160.0f) {
        ++out.snap_count;
        return;
    }

    auto emit_linear = [&]() {
        PrecomputedElem pe{};
        pe.index = elem_index;
        pe.op = PrecompOp::Linear;
        pe.tx0 = tx0; pe.dtx = dtx;
        pe.ty0 = ty0; pe.dty = dty;
        pe.p0 = a0; pe.dp0 = a1 - a0;
        pe.p1 = b0; pe.dp1 = b1 - b0;
        pe.p2 = c0; pe.dp2 = c1 - c0;
        pe.p3 = d0; pe.dp3 = d1 - d0;
        out.moving.push_back(pe);
        ++out.interp_count;
    };

    const float det0 = a0 * d0 - b0 * c0;
    const float det1 = a1 * d1 - b1 * c1;
    if (std::fabs(det0) < 1e-6f || std::fabs(det1) < 1e-6f) {
        emit_linear();
        return;
    }

    const bool mirror0 = det0 < 0.0f;
    const bool mirror1 = det1 < 0.0f;
    if (mirror0 != mirror1) {
        ++out.snap_count;
        return;
    }

    const float c0p = mirror0 ? -c0 : c0;
    const float d0p = mirror0 ? -d0 : d0;
    const float c1p = mirror1 ? -c1 : c1;
    const float d1p = mirror1 ? -d1 : d1;

    const float trace0 = a0 + d0p;
    const float skew0 = b0 - c0p;
    const float trace1 = a1 + d1p;
    const float skew1 = b1 - c1p;

    if (trace0 * trace0 + skew0 * skew0 < 1e-10f ||
        trace1 * trace1 + skew1 * skew1 < 1e-10f) {
        emit_linear();
        return;
    }

    constexpr float kPi = 3.14159265358979323846f;
    const float theta0 = std::atan2(skew0, trace0);
    const float theta1 = std::atan2(skew1, trace1);
    float dtheta = theta1 - theta0;
    while (dtheta > kPi) dtheta -= 2.0f * kPi;
    while (dtheta < -kPi) dtheta += 2.0f * kPi;

    if (std::fabs(dtheta) > 1.75f) {
        ++out.snap_count;
        return;
    }

    // For tiny rotations (|dtheta| <= 0.06 rad ~ 3.4 deg), linear matrix blend has max
    // midpoint scale error < 0.045%, below half a float16 ULP (0.098%), avoiding trig entirely.
    if (std::fabs(dtheta) <= 0.06f) {
        emit_linear();
        return;
    }

    const float cth0 = std::cos(theta0);
    const float sth0 = std::sin(theta0);
    const float s0_00 = cth0 * a0 + sth0 * b0;
    const float s0_01 = cth0 * c0p + sth0 * d0p;
    const float s0_10 = -sth0 * a0 + cth0 * b0;
    const float s0_11 = -sth0 * c0p + cth0 * d0p;

    const float cth1 = std::cos(theta1);
    const float sth1 = std::sin(theta1);
    const float s1_00 = cth1 * a1 + sth1 * b1;
    const float s1_01 = cth1 * c1p + sth1 * d1p;
    const float s1_10 = -sth1 * a1 + cth1 * b1;
    const float s1_11 = -sth1 * c1p + cth1 * d1p;

    PrecomputedElem pe{};
    pe.index = elem_index;
    pe.op = PrecompOp::Polar;
    pe.mirror = mirror0 ? 1u : 0u;
    pe.tx0 = tx0; pe.dtx = dtx;
    pe.ty0 = ty0; pe.dty = dty;
    pe.p0 = s0_00; pe.dp0 = s1_00 - s0_00;
    pe.p1 = s0_01; pe.dp1 = s1_01 - s0_01;
    pe.p2 = s0_10; pe.dp2 = s1_10 - s0_10;
    pe.p3 = s0_11; pe.dp3 = s1_11 - s0_11;
    pe.theta0 = theta0;
    pe.dtheta = dtheta;
    out.moving.push_back(pe);
    ++out.interp_count;
}

inline void BuildPrecomputedFramePair(const DstAnimFrame& f0,
                                      const DstAnimFrame& f1,
                                      PrecomputedFramePair& out) {
    out.interp_count = 0;
    out.snap_count = 0;
    out.moving.clear();
    if (f0.num_elems == 0 || !f0.elems || f1.num_elems == 0 || !f1.elems) {
        return;
    }
    out.moving.reserve(f0.num_elems);

    uint8_t stack_used[256] = {};
    std::vector<uint8_t> heap_used;
    uint8_t* used = stack_used;
    if (f1.num_elems > 256u) {
        heap_used.assign(f1.num_elems, 0u);
        used = heap_used.data();
    }

    uint8_t stack_matched[256] = {};
    std::vector<uint8_t> heap_matched;
    uint8_t* matched = stack_matched;
    if (f0.num_elems > 256u) {
        heap_matched.assign(f0.num_elems, 0u);
        matched = heap_matched.data();
    }

    for (uint32_t i = 0; i < f0.num_elems; ++i) {
        const DstAnimElement& e0 = f0.elems[i];
        if (i < f1.num_elems && !used[i]) {
            const DstAnimElement& e1 = f1.elems[i];
            if (e1.layer_hash == e0.layer_hash &&
                e1.symbol_hash == e0.symbol_hash &&
                e1.frame_num == e0.frame_num) {
                used[i] = 1u;
                matched[i] = 1u;
                PrecomputeElementPair(static_cast<uint16_t>(i), e0, e1, out);
            }
        }
    }

    for (uint32_t i = 0; i < f0.num_elems; ++i) {
        if (matched[i]) continue;
        const DstAnimElement& e0 = f0.elems[i];
        const float tx0 = HalfToFloat(e0.tx);
        const float ty0 = HalfToFloat(e0.ty);

        uint32_t best_j = UINT32_MAX;
        bool best_same_frame = false;
        float best_dist2 = (std::numeric_limits<float>::max)();

        for (uint32_t j = 0; j < f1.num_elems; ++j) {
            if (used[j]) continue;
            const DstAnimElement& e1 = f1.elems[j];
            if (e1.layer_hash != e0.layer_hash || e1.symbol_hash != e0.symbol_hash) {
                continue;
            }
            const bool same_frame = (e1.frame_num == e0.frame_num);
            if (best_same_frame && !same_frame) {
                continue;
            }
            const float dx = HalfToFloat(e1.tx) - tx0;
            const float dy = HalfToFloat(e1.ty) - ty0;
            const float dist2 = dx * dx + dy * dy;
            if (best_j == UINT32_MAX || (same_frame && !best_same_frame) || dist2 < best_dist2) {
                best_j = j;
                best_same_frame = same_frame;
                best_dist2 = dist2;
            }
        }

        if (best_j != UINT32_MAX) {
            used[best_j] = 1u;
            PrecomputeElementPair(static_cast<uint16_t>(i), e0, f1.elems[best_j], out);
        }
    }
}

inline void EvaluatePrecomputedFramePair(const DstAnimFrame& f0,
                                         const PrecomputedFramePair& pair,
                                         float frac,
                                         DstAnimElement* out_elems) {
    if (!out_elems || f0.num_elems == 0 || !f0.elems) return;
    std::memcpy(out_elems, f0.elems, static_cast<size_t>(f0.num_elems) * sizeof(DstAnimElement));

    for (const PrecomputedElem& pe : pair.moving) {
        DstAnimElement& dst = out_elems[pe.index];
        if (pe.op == PrecompOp::Linear) {
            dst.m_a = FloatToHalf(pe.p0 + frac * pe.dp0);
            dst.m_b = FloatToHalf(pe.p1 + frac * pe.dp1);
            dst.m_c = FloatToHalf(pe.p2 + frac * pe.dp2);
            dst.m_d = FloatToHalf(pe.p3 + frac * pe.dp3);
        } else {
            const float s_00 = pe.p0 + frac * pe.dp0;
            const float s_01 = pe.p1 + frac * pe.dp1;
            const float s_10 = pe.p2 + frac * pe.dp2;
            const float s_11 = pe.p3 + frac * pe.dp3;
            const float theta = pe.theta0 + frac * pe.dtheta;
            const float cth = std::cos(theta);
            const float sth = std::sin(theta);
            const float out_a = cth * s_00 - sth * s_10;
            const float out_b = sth * s_00 + cth * s_10;
            float out_c = cth * s_01 - sth * s_11;
            float out_d = sth * s_01 + cth * s_11;
            if (pe.mirror) {
                out_c = -out_c;
                out_d = -out_d;
            }
            dst.m_a = FloatToHalf(out_a);
            dst.m_b = FloatToHalf(out_b);
            dst.m_c = FloatToHalf(out_c);
            dst.m_d = FloatToHalf(out_d);
        }
        dst.tx = FloatToHalf(pe.tx0 + frac * pe.dtx);
        dst.ty = FloatToHalf(pe.ty0 + frac * pe.dty);
    }
}

// 2-way set-associative thread-local cache of frac-independent (anim, idx0, idx1) decompositions.
class FramePairCache {
public:
    static constexpr size_t kNumSets = 1024; // 2048 total cached frame pairs

    FramePairCache() : sets_(kNumSets) {}

    void Clear() {
        for (auto& s : sets_) {
            for (int w = 0; w < 2; ++w) {
                s.ways[w].anim = nullptr;
                s.ways[w].f0_elems = nullptr;
                s.ways[w].f1_elems = nullptr;
                s.ways[w].pair.moving.clear();
            }
            s.lru_victim = 0;
        }
    }

    const PrecomputedFramePair& GetOrBuild(const DstAnimation* anim,
                                           uint32_t idx0,
                                           uint32_t idx1,
                                           const DstAnimFrame& f0,
                                           const DstAnimFrame& f1,
                                           bool* out_hit = nullptr) {
        Set& set = sets_[HashKey(anim, idx0, idx1)];
        for (int w = 0; w < 2; ++w) {
            Slot& s = set.ways[w];
            if (s.anim == anim && s.idx0 == idx0 && s.idx1 == idx1 &&
                s.f0_elems == f0.elems && s.f1_elems == f1.elems &&
                s.f0_num_elems == f0.num_elems && s.f1_num_elems == f1.num_elems) {
                set.lru_victim = static_cast<uint8_t>(w ^ 1);
                if (out_hit) *out_hit = true;
                return s.pair;
            }
        }
        const int w = set.lru_victim & 1;
        set.lru_victim = static_cast<uint8_t>(w ^ 1);
        Slot& s = set.ways[w];
        s.anim = anim;
        s.idx0 = idx0;
        s.idx1 = idx1;
        s.f0_elems = f0.elems;
        s.f1_elems = f1.elems;
        s.f0_num_elems = f0.num_elems;
        s.f1_num_elems = f1.num_elems;
        BuildPrecomputedFramePair(f0, f1, s.pair);
        if (out_hit) *out_hit = false;
        return s.pair;
    }

private:
    struct Slot {
        const DstAnimation* anim = nullptr;
        uint32_t idx0 = 0;
        uint32_t idx1 = 0;
        const DstAnimElement* f0_elems = nullptr;
        const DstAnimElement* f1_elems = nullptr;
        uint32_t f0_num_elems = 0;
        uint32_t f1_num_elems = 0;
        PrecomputedFramePair pair;
    };

    struct Set {
        Slot ways[2];
        uint8_t lru_victim = 0;
    };

    static size_t HashKey(const DstAnimation* anim, uint32_t idx0, uint32_t idx1) {
        uint64_t h = reinterpret_cast<uintptr_t>(anim) >> 4;
        h ^= (static_cast<uint64_t>(idx0) << 17) | static_cast<uint64_t>(idx1);
        h *= 11400714819323198485ULL;
        return static_cast<size_t>(h >> 54) & (kNumSets - 1u);
    }

    std::vector<Set> sets_;
};

} // namespace dst::anim_interp
