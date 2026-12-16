#ifdef NDEBUG
#undef NDEBUG
#endif

#include "anim_interp_math.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#define DST_POPEN _popen
#define DST_PCLOSE _pclose
#else
#define DST_POPEN popen
#define DST_PCLOSE pclose
#endif

using namespace dst::anim_interp;

namespace {

bool FileExists(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

std::vector<uint8_t> ReadZipEntry(const char* zip_path, const char* entry) {
    std::string cmd = std::string("unzip -p \"") + zip_path + "\" \"" + entry + "\"";
#ifdef _WIN32
    std::FILE* fp = DST_POPEN(cmd.c_str(), "rb");
#else
    std::FILE* fp = DST_POPEN(cmd.c_str(), "r");
#endif
    assert(fp != nullptr);
    std::vector<uint8_t> out;
    uint8_t buf[16384];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0) {
        out.insert(out.end(), buf, buf + n);
    }
    int rc = DST_PCLOSE(fp);
    assert(rc == 0);
    return out;
}

bool NearF(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}

DstAnimElement MakeElement(uint32_t layer_hash,
                           uint32_t symbol_hash,
                           uint32_t frame_num,
                           float a,
                           float b,
                           float c,
                           float d,
                           float tx,
                           float ty) {
    DstAnimElement e{};
    e.layer_hash = layer_hash;
    e.symbol_hash = symbol_hash;
    e.frame_num = frame_num;
    e.m_a = FloatToHalf(a);
    e.m_b = FloatToHalf(b);
    e.m_c = FloatToHalf(c);
    e.m_d = FloatToHalf(d);
    e.tx = FloatToHalf(tx);
    e.ty = FloatToHalf(ty);
    return e;
}

void TestHalfFloatRoundTrip() {
    assert(FloatToHalf(0.0f) == 0u);
    assert(FloatToHalf(-0.0f) == 0u);
    assert(HalfToFloat(0u) == 0.0f);
    assert(HalfToFloat(0x8000u) == 0.0f); // exp == 0 flushed to 0 matching DST unpacker

    // Subnormal float32 flushed to 0
    assert(FloatToHalf(1e-6f) == 0u);
    assert(HalfToFloat(0x0001u) == 0.0f);

    // NaN -> 0
    assert(FloatToHalf(std::numeric_limits<float>::quiet_NaN()) == 0u);

    // Exact 1.0, -1.0, 0.5, -147.75
    assert(FloatToHalf(1.0f) == 0x3c00u);
    assert(FloatToHalf(-1.0f) == 0xbc00u);
    assert(HalfToFloat(0x3c00u) == 1.0f);
    assert(HalfToFloat(0xbc00u) == -1.0f);
    assert(NearF(HalfToFloat(FloatToHalf(0.5f)), 0.5f, 1e-5f));
    assert(NearF(HalfToFloat(FloatToHalf(-147.75f)), -147.75f, 0.05f));

    // Max finite & overflow clamping
    assert(FloatToHalf(65504.0f) == 0x7bffu);
    assert(FloatToHalf(-65504.0f) == 0xfbffu);
    assert(FloatToHalf(100000.0f) == 0x7bffu);
    assert(FloatToHalf(-100000.0f) == 0xfbffu);
    assert(NearF(HalfToFloat(0x7bffu), 65504.0f, 1.0f));
    assert(NearF(HalfToFloat(0xfbffu), -65504.0f, 1.0f));

    std::printf("[PASS] HalfToFloat / FloatToHalf round-trip\n");
}

void TestComputeFramePair() {
    // mode 0 (clamp): 10 frames @ 30 FPS
    {
        FramePair fp0 = ComputeFramePair(10, 30.0f, 0, 0.0f);
        assert(fp0.idx0 == 0 && !fp0.should_interp);

        FramePair fp_mid = ComputeFramePair(10, 30.0f, 0, 0.5f / 30.0f);
        assert(fp_mid.idx0 == 0 && fp_mid.idx1 == 1 && NearF(fp_mid.frac, 0.5f, 1e-4f) && fp_mid.should_interp);

        // Near eps boundary: matches Animation::GetFrameIndex((t + 0.001f) * 30.0f)
        // t = 1/30 - 0.0005 -> (t + 0.001) * 30 = 1.015 -> idx0 = 1
        FramePair fp_eps = ComputeFramePair(10, 30.0f, 0, (1.0f / 30.0f) - 0.0005f);
        assert(fp_eps.idx0 == 1);

        FramePair fp_end = ComputeFramePair(10, 30.0f, 0, 1.0f);
        assert(fp_end.idx0 == 9 && fp_end.idx1 == 9 && !fp_end.should_interp);
    }

    // mode 1 (loop): wraps num_frames - 1 -> 0 smoothly
    {
        FramePair fp_wrap = ComputeFramePair(10, 30.0f, 1, 9.5f / 30.0f);
        assert(fp_wrap.idx0 == 9 && fp_wrap.idx1 == 0 && NearF(fp_wrap.frac, 0.5f, 1e-4f) && fp_wrap.should_interp);

        FramePair fp_loop2 = ComputeFramePair(10, 30.0f, 1, 10.25f / 30.0f);
        assert(fp_loop2.idx0 == 0 && fp_loop2.idx1 == 1 && NearF(fp_loop2.frac, 0.25f, 1e-4f) && fp_loop2.should_interp);
    }

    // mode 2 (percent [0,1]): 11 frames -> index [0..10]
    {
        FramePair fp_pct = ComputeFramePair(11, 30.0f, 2, 0.25f);
        assert(fp_pct.idx0 == 2 && fp_pct.idx1 == 3 && NearF(fp_pct.frac, 0.5f, 1e-4f) && fp_pct.should_interp);

        FramePair fp_pct_end = ComputeFramePair(11, 30.0f, 2, 1.5f);
        assert(fp_pct_end.idx0 == 10 && fp_pct_end.idx1 == 10 && !fp_pct_end.should_interp);
    }

    std::printf("[PASS] ComputeFramePair modes 0/1/2 and eps boundary\n");
}

void TestSubtickClock() {
    constexpr float kTickDt = 1.0f / 30.0f;

    // 60 Hz: alternating 0.0 and 0.5 * tick_dt
    {
        SubtickClock clk;
        const float dt60 = 1.0f / 60.0f;
        clk.OnSimTick(0, kTickDt);
        assert(NearF(clk.OnRenderFrame(0, dt60), 0.0f, 1e-5f));
        assert(NearF(clk.OnRenderFrame(1, dt60), 0.5f * kTickDt, 1e-5f));
        clk.OnSimTick(2, kTickDt);
        assert(NearF(clk.OnRenderFrame(2, dt60), 0.0f, 1e-5f));
        assert(NearF(clk.OnRenderFrame(3, dt60), 0.5f * kTickDt, 1e-5f));
    }

    // 120 Hz: 0.0, 0.25, 0.50, 0.75 * tick_dt
    {
        SubtickClock clk;
        const float dt120 = 1.0f / 120.0f;
        clk.OnSimTick(0, kTickDt);
        assert(NearF(clk.OnRenderFrame(0, dt120), 0.00f * kTickDt, 1e-5f));
        assert(NearF(clk.OnRenderFrame(1, dt120), 0.25f * kTickDt, 1e-5f));
        assert(NearF(clk.OnRenderFrame(2, dt120), 0.50f * kTickDt, 1e-5f));
        assert(NearF(clk.OnRenderFrame(3, dt120), 0.75f * kTickDt, 1e-5f));
        clk.OnSimTick(4, kTickDt);
        assert(NearF(clk.OnRenderFrame(4, dt120), 0.00f * kTickDt, 1e-5f));
    }

    // 144 Hz: fractional phase preservation without sawtooth reset drift
    {
        SubtickClock clk;
        const float dt144 = 1.0f / 144.0f;
        float accum = 0.0f;
        uint64_t f = 0;
        clk.OnSimTick(f, kTickDt);
        assert(NearF(clk.OnRenderFrame(f, dt144), 0.0f, 1e-5f));
        for (int step = 1; step <= 10; ++step) {
            ++f;
            accum += dt144;
            if (accum >= kTickDt) {
                accum -= kTickDt;
                clk.OnSimTick(f, kTickDt);
            }
            float sub = clk.OnRenderFrame(f, dt144);
            assert(NearF(sub, accum, 1e-4f));
        }
    }

    // Pause freeze -> subtick returns 0.0f when sim ticks stop
    {
        SubtickClock clk;
        const float dt60 = 1.0f / 60.0f;
        clk.OnSimTick(0, kTickDt);
        assert(NearF(clk.OnRenderFrame(0, dt60), 0.0f, 1e-5f));
        assert(clk.OnRenderFrame(1, dt60) > 0.0f);
        for (uint64_t f = 2; f <= 8; ++f) {
            clk.OnRenderFrame(f, dt60);
        }
        assert(NearF(clk.CurrentSubtick(), 0.0f, 1e-6f));
    }

    // Regression: 57.1 FPS + 100ms hitch (3 sim ticks in 1 render frame) recovers immediately without pegging at 33.30ms
    {
        SubtickClock clk;
        const float dt57 = 1.0f / 57.1f;
        uint64_t f = 0;
        float accum = 0.0f;
        clk.OnSimTick(f, kTickDt);
        clk.OnRenderFrame(f, dt57);

        // Inject a 100ms frame hitch causing 3 sim ticks in a single render frame
        ++f;
        clk.OnSimTick(f, kTickDt);
        clk.OnRenderFrame(f, 0.100f);
        assert(clk.CurrentSubtick() <= kTickDt * 0.95f + 1e-6f);

        double nz_sum_ms = 0.0;
        int nz_cnt = 0;
        for (int i = 0; i < 120; ++i) {
            ++f;
            accum += dt57;
            if (accum >= kTickDt) {
                accum -= kTickDt;
                clk.OnSimTick(f, kTickDt);
            }
            const float sub = clk.OnRenderFrame(f, dt57);
            assert(sub >= 0.0f && sub <= kTickDt * 0.95f + 1e-6f);
            if (sub > 0.0001f) {
                nz_sum_ms += static_cast<double>(sub) * 1000.0;
                ++nz_cnt;
            }
        }
        assert(nz_cnt > 0);
        const double avg_ms = nz_sum_ms / static_cast<double>(nz_cnt);
        assert(avg_ms >= 10.0 && avg_ms <= 22.0);
    }

    // ClampSimAccumToSubtick: timeScale = 0.1 smooth progression + boundary guards
    {
        assert(NearF(ClampSimAccumToSubtick(-0.01f, kTickDt), 0.0f, 1e-6f));
        assert(NearF(ClampSimAccumToSubtick(std::numeric_limits<float>::quiet_NaN(), kTickDt), 0.0f, 1e-6f));
        // 32.5 ms clamps cleanly below tick_dt - 1.2 ms (~32.13 ms)
        const float clamped = ClampSimAccumToSubtick(0.0325f, kTickDt);
        assert(clamped <= kTickDt - 0.0012f + 1e-6f && clamped > 0.031f);

        // 20 render frames at 60 FPS, timeScale = 0.1 (dt_accum += 1/600s = 1.667ms per frame)
        float prev = -1.0f;
        for (int i = 0; i < 20; ++i) {
            const float raw = static_cast<float>(i) * (1.0f / 600.0f);
            const float sub = ClampSimAccumToSubtick(raw, kTickDt);
            assert(sub > prev && sub <= kTickDt - 0.0012f + 1e-6f);
            prev = sub;
        }
    }

    // SubtickClock with timeScale = 0.1 over 40 frames at 60 FPS (2 full 333ms slow-motion ticks, zero pause false trigger)
    {
        SubtickClock clk;
        const float dt60 = 1.0f / 60.0f;
        float accum = 0.0f;
        uint64_t f = 0;
        clk.OnSimTick(f, kTickDt);
        assert(NearF(clk.OnRenderFrame(f, dt60, 0.1f), 0.0f, 1e-5f));
        for (int step = 1; step <= 40; ++step) {
            ++f;
            accum += dt60 * 0.1f;
            if (accum >= kTickDt) {
                accum -= kTickDt;
                clk.OnSimTick(f, kTickDt);
            }
            const float sub = clk.OnRenderFrame(f, dt60, 0.1f);
            assert(NearF(sub, std::min(accum, kTickDt * 0.95f), 2e-4f));
        }
    }

    std::printf("[PASS] SubtickClock 60/120/144 Hz, pause freeze, hitch recovery, and timeScale=0.1\n");
}

void TestInterpolateElement2D() {
    // 1. Pure translation
    {
        DstAnimElement e0 = MakeElement(1, 2, 0, 1, 0, 0, 1, 10.0f, -20.0f);
        DstAnimElement e1 = MakeElement(1, 2, 0, 1, 0, 0, 1, 30.0f, 20.0f);
        DstAnimElement out{};
        bool snapped = false;
        InterpolateElement2D(e0, e1, 0.5f, out, &snapped);
        assert(!snapped);
        assert(NearF(HalfToFloat(out.tx), 20.0f, 0.05f));
        assert(NearF(HalfToFloat(out.ty), 0.0f, 0.05f));
    }

    // 2. 90-degree CCW rotation: mid-frame must preserve unit scale (~0.7071), NOT shrink to 0.5
    {
        DstAnimElement e0 = MakeElement(1, 2, 3, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
        DstAnimElement e1 = MakeElement(1, 2, 3, 0.0f, 1.0f, -1.0f, 0.0f, 0.0f, 0.0f);
        DstAnimElement out{};
        bool snapped = false;
        InterpolateElement2D(e0, e1, 0.5f, out, &snapped);
        assert(!snapped);
        const float a = HalfToFloat(out.m_a);
        const float b = HalfToFloat(out.m_b);
        const float c = HalfToFloat(out.m_c);
        const float d = HalfToFloat(out.m_d);
        const float det = a * d - b * c;
        assert(NearF(a, 0.7071f, 0.01f));
        assert(NearF(b, 0.7071f, 0.01f));
        assert(NearF(c, -0.7071f, 0.01f));
        assert(NearF(d, 0.7071f, 0.01f));
        assert(NearF(det, 1.0f, 0.02f));
        assert(out.layer_hash == 1 && out.symbol_hash == 2 && out.frame_num == 3);
    }

    // 3. Shortest-angle wrap across +-pi (+170 deg -> -170 deg goes through +180 deg)
    {
        constexpr float kDeg = 3.14159265f / 180.0f;
        const float t0 = 170.0f * kDeg;
        const float t1 = -170.0f * kDeg;
        DstAnimElement e0 = MakeElement(1, 2, 0, std::cos(t0), std::sin(t0), -std::sin(t0), std::cos(t0), 0, 0);
        DstAnimElement e1 = MakeElement(1, 2, 0, std::cos(t1), std::sin(t1), -std::sin(t1), std::cos(t1), 0, 0);
        DstAnimElement out{};
        bool snapped = false;
        InterpolateElement2D(e0, e1, 0.5f, out, &snapped);
        assert(!snapped);
        assert(NearF(HalfToFloat(out.m_a), -1.0f, 0.01f));
        assert(NearF(HalfToFloat(out.m_b), 0.0f, 0.01f));
    }

    // 4. Mirrored sprite (det < 0) rotation & scale preservation
    {
        DstAnimElement e0 = MakeElement(1, 2, 0, -0.85f, 0.0f, 0.0f, 0.85f, 0, 0);
        // Rotated mirror by 90 deg CCW around origin while keeping negative X scale
        constexpr float t = 3.14159265f / 2.0f;
        DstAnimElement e1 = MakeElement(1, 2, 0,
                                        -0.85f * std::cos(t), -0.85f * std::sin(t),
                                        -0.85f * std::sin(t), 0.85f * std::cos(t),
                                        0, 0);
        DstAnimElement out{};
        bool snapped = false;
        InterpolateElement2D(e0, e1, 0.5f, out, &snapped);
        assert(!snapped);
        const float a = HalfToFloat(out.m_a);
        const float b = HalfToFloat(out.m_b);
        const float c = HalfToFloat(out.m_c);
        const float d = HalfToFloat(out.m_d);
        assert(NearF(a * d - b * c, -0.85f * 0.85f, 0.03f));
    }

    // 5. Reflection flip snap guard (det0 * det1 < 0)
    {
        DstAnimElement e0 = MakeElement(1, 2, 0, 1.0f, 0.0f, 0.0f, 1.0f, 5.0f, 5.0f);
        DstAnimElement e1 = MakeElement(1, 2, 0, -1.0f, 0.0f, 0.0f, 1.0f, 6.0f, 6.0f);
        DstAnimElement out{};
        bool snapped = false;
        InterpolateElement2D(e0, e1, 0.5f, out, &snapped);
        assert(snapped);
        assert(out.m_a == e0.m_a && out.tx == e0.tx);
    }

    // 6. Teleport jump snap guard (> 160 px)
    {
        DstAnimElement e0 = MakeElement(1, 2, 0, 1, 0, 0, 1, 0.0f, 0.0f);
        DstAnimElement e1 = MakeElement(1, 2, 0, 1, 0, 0, 1, 250.0f, 0.0f);
        DstAnimElement out{};
        bool snapped = false;
        InterpolateElement2D(e0, e1, 0.5f, out, &snapped);
        assert(snapped && out.tx == e0.tx);
    }

    // 7. Large rotation snap guard (> 1.75 rad)
    {
        constexpr float t1 = 2.2f;
        DstAnimElement e0 = MakeElement(1, 2, 0, 1, 0, 0, 1, 0, 0);
        DstAnimElement e1 = MakeElement(1, 2, 0, std::cos(t1), std::sin(t1), -std::sin(t1), std::cos(t1), 0, 0);
        DstAnimElement out{};
        bool snapped = false;
        InterpolateElement2D(e0, e1, 0.5f, out, &snapped);
        assert(snapped && out.m_a == e0.m_a);
    }

    // 8. Zero-det collapsed bone linear fallback
    {
        DstAnimElement e0 = MakeElement(1, 2, 0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
        DstAnimElement e1 = MakeElement(1, 2, 0, 1.0f, 0.0f, 0.0f, 1.0f, 10.0f, 20.0f);
        DstAnimElement out{};
        bool snapped = false;
        InterpolateElement2D(e0, e1, 0.5f, out, &snapped);
        assert(!snapped);
        assert(NearF(HalfToFloat(out.m_a), 0.5f, 0.01f));
        assert(NearF(HalfToFloat(out.tx), 5.0f, 0.05f));
    }

    std::printf("[PASS] InterpolateElement2D TRS rotation, mirror, and snap guards\n");
}

void TestInterpolateFrameElements() {
    // Reordered elements + duplicate (layer, symbol) matched by position + unmatched fallback
    DstAnimElement f0_elems[] = {
        MakeElement(10, 100, 0, 1, 0, 0, 1, 0.0f, 0.0f),    // 0: matches f1[2]
        MakeElement(10, 100, 1, 1, 0, 0, 1, 50.0f, 0.0f),   // 1: duplicate symbol, diff pos & frame -> f1[0]
        MakeElement(20, 200, 0, 1, 0, 0, 1, 99.0f, 10.0f),  // 2: missing in f1 -> keep unchanged
    };
    DstAnimElement f1_elems[] = {
        MakeElement(10, 100, 1, 1, 0, 0, 1, 60.0f, 0.0f),
        MakeElement(30, 300, 0, 1, 0, 0, 1, 5.0f, 5.0f),
        MakeElement(10, 100, 0, 1, 0, 0, 1, 10.0f, 0.0f),
    };

    DstAnimFrame f0{};
    f0.elems = f0_elems;
    f0.num_elems = 3;

    DstAnimFrame f1{};
    f1.elems = f1_elems;
    f1.num_elems = 3;

    DstAnimElement out[3]{};
    uint32_t interp_cnt = 0;
    uint32_t snap_cnt = 0;
    InterpolateFrameElements(f0, f1, 0.5f, out, &interp_cnt, &snap_cnt);

    assert(interp_cnt == 2 && snap_cnt == 0);
    assert(out[0].layer_hash == 10 && out[0].symbol_hash == 100 && out[0].frame_num == 0);
    assert(NearF(HalfToFloat(out[0].tx), 5.0f, 0.05f));
    assert(out[1].frame_num == 1 && NearF(HalfToFloat(out[1].tx), 55.0f, 0.05f));
    assert(out[2].layer_hash == 20 && NearF(HalfToFloat(out[2].tx), 99.0f, 0.05f));

    std::printf("[PASS] InterpolateFrameElements reordering and duplicate disambiguation\n");
}

void TestRealPigActionsAnimBin() {
    const char* zip_path = "/Volumes/Z/SteamLibrary/steamapps/common/Don't Starve Together/dontstarve_steam.app/Contents/data/anim/ds_pig_actions.zip";
    if (!FileExists(zip_path)) {
        std::printf("[SKIP] Real ds_pig_actions.zip anim.bin test (local DST asset not present)\n");
        return;
    }

    std::vector<uint8_t> bin = ReadZipEntry(zip_path, "anim.bin");
    assert(bin.size() > 64 && std::memcmp(bin.data(), "ANIM", 4) == 0);

    size_t off = 24; // past magic(4), ver(4), total_elems(4), total_frames(4), num_events(4), num_anims(4)
    auto read_u32 = [&](uint32_t& v) {
        assert(off + 4 <= bin.size());
        std::memcpy(&v, bin.data() + off, 4);
        off += 4;
    };
    auto read_f32 = [&](float& v) {
        assert(off + 4 <= bin.size());
        std::memcpy(&v, bin.data() + off, 4);
        off += 4;
    };

    uint32_t name_len = 0;
    read_u32(name_len);
    off += name_len; // name
    off += 1;        // facing byte
    uint32_t bank_hash = 0;
    read_u32(bank_hash);
    float fps = 0.0f;
    read_f32(fps);
    uint32_t num_frames = 0;
    read_u32(num_frames);
    assert(NearF(fps, 30.0f, 0.1f) && num_frames >= 2);

    std::vector<std::vector<DstAnimElement>> frames(2);
    for (int fi = 0; fi < 2; ++fi) {
        off += 16; // bbox
        uint32_t num_events = 0;
        read_u32(num_events);
        off += num_events * 4;
        uint32_t num_elems = 0;
        read_u32(num_elems);
        assert(num_elems > 0 && num_elems < 512);
        frames[fi].reserve(num_elems);
        for (uint32_t ei = 0; ei < num_elems; ++ei) {
            uint32_t sym = 0, fnum = 0, layer = 0;
            float a = 0, b = 0, c = 0, d = 0, tx = 0, ty = 0, z = 0;
            read_u32(sym);
            read_u32(fnum);
            read_u32(layer);
            read_f32(a);
            read_f32(b);
            read_f32(c);
            read_f32(d);
            read_f32(tx);
            read_f32(ty);
            read_f32(z);
            (void)z;
            frames[fi].push_back(MakeElement(layer, sym, fnum, a, b, c, d, tx, ty));
        }
    }

    DstAnimFrame f0{};
    f0.elems = frames[0].data();
    f0.num_elems = static_cast<uint32_t>(frames[0].size());
    DstAnimFrame f1{};
    f1.elems = frames[1].data();
    f1.num_elems = static_cast<uint32_t>(frames[1].size());

    std::vector<DstAnimElement> out(f0.num_elems);
    uint32_t interp_cnt = 0;
    uint32_t snap_cnt = 0;
    InterpolateFrameElements(f0, f1, 0.5f, out.data(), &interp_cnt, &snap_cnt);

    assert(interp_cnt > 0);
    for (const auto& e : out) {
        assert(std::isfinite(HalfToFloat(e.m_a)));
        assert(std::isfinite(HalfToFloat(e.m_b)));
        assert(std::isfinite(HalfToFloat(e.m_c)));
        assert(std::isfinite(HalfToFloat(e.m_d)));
        assert(std::isfinite(HalfToFloat(e.tx)));
        assert(std::isfinite(HalfToFloat(e.ty)));
    }

    std::printf("[PASS] Real ds_pig_actions.zip anim.bin interpolation (%u/%u elems interp, %u snaps)\n",
                interp_cnt, f0.num_elems, snap_cnt);
}

void TestActiveAnimTable() {
    ActiveAnimTable tbl;
    float mult = 0.0f;

    // Basic record / lookup & key==0 / seq==0 guards
    tbl.Record(0u, 1u, 1.0f);
    assert(!tbl.Lookup(0u, 1u, mult));
    tbl.Record(0x1000u, 0u, 1.0f);
    assert(!tbl.Lookup(0x1000u, 0u, mult));

    tbl.Record(0x100000u, 1u, 1.5f);
    assert(tbl.Lookup(0x100000u, 1u, mult) && NearF(mult, 1.5f, 1e-6f));

    // Same-key update overwrites delta_mult cleanly
    tbl.Record(0x100000u, 1u, 2.25f);
    assert(tbl.Lookup(0x100000u, 1u, mult) && NearF(mult, 2.25f, 1e-6f));

    // Stale-tick auto-eviction: seq 1 entry is invisible on seq 2
    assert(!tbl.Lookup(0x100000u, 2u, mult));

    // High-count insert (2000 keys) -> 0 misses
    for (uint32_t i = 0; i < 2000u; ++i) {
        const uintptr_t key = static_cast<uintptr_t>(0x20000000u) + static_cast<uintptr_t>(i) * 0x180u;
        tbl.Record(key, 3u, 1.0f + static_cast<float>(i) * 0.01f);
    }
    for (uint32_t i = 0; i < 2000u; ++i) {
        const uintptr_t key = static_cast<uintptr_t>(0x20000000u) + static_cast<uintptr_t>(i) * 0x180u;
        assert(tbl.Lookup(key, 3u, mult));
        assert(NearF(mult, 1.0f + static_cast<float>(i) * 0.01f, 1e-4f));
    }

    // Old seq 1 entry evicted or ignored; seq 4 overwrites slots cleanly
    assert(!tbl.Lookup(0x100000u, 3u, mult));
    std::printf("[PASS] ActiveAnimTable record/lookup, eviction, and 2000-key stress test\n");
}

} // namespace

int main() {
    TestHalfFloatRoundTrip();
    TestComputeFramePair();
    TestSubtickClock();
    TestInterpolateElement2D();
    TestInterpolateFrameElements();
    TestRealPigActionsAnimBin();
    TestActiveAnimTable();
    return 0;
}
