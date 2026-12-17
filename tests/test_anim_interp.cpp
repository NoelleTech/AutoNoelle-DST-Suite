#ifdef NDEBUG
#undef NDEBUG
#endif

#include "../archive/anim_interp/anim_interp_math.h"
#include "../archive/anim_interp/anim_interp_win64_resolver.h"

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

void WriteLE32(std::vector<uint8_t>& buf, size_t off, uint32_t v) {
    assert(off + 4 <= buf.size());
    std::memcpy(buf.data() + off, &v, 4);
}

void WriteLE64(std::vector<uint8_t>& buf, size_t off, uint64_t v) {
    assert(off + 8 <= buf.size());
    std::memcpy(buf.data() + off, &v, 8);
}

void TestWin64ResolverSyntheticShiftedOffsets() {
    // Simulate a future DST update where EVERY struct offset, stack size, alignment padding,
    // and Sim multiple-inheritance thunk adjustment has shifted.
    constexpr uint64_t kTextVA = 0x140001000ULL;
    constexpr uint64_t kRdataVA = 0x140500000ULL;
    constexpr uint64_t kDataVA = 0x140600000ULL;

    std::vector<uint8_t> text(0x2000, 0xcc);
    std::vector<uint8_t> rdata(0x1000, 0x00);
    std::vector<uint8_t> data(0x1000, 0x00);

    auto emit_str = [&](size_t& rcur, const char* s) -> uint64_t {
        const size_t len = std::strlen(s) + 1;
        std::memcpy(rdata.data() + rcur, s, len);
        const uint64_t va = kRdataVA + rcur;
        rcur = (rcur + len + 7) & ~size_t(7);
        return va;
    };

    auto emit_lua_entry = [&](size_t& dcur, uint64_t str_va, uint64_t fn_va) {
        WriteLE64(data, dcur, str_va);
        WriteLE64(data, dcur + 8, fn_va);
        WriteLE64(data, dcur + 16, 0);
        dcur += 0x18;
    };

    auto emit_bytes = [&](size_t off, std::initializer_list<uint8_t> bs) {
        size_t i = 0;
        for (uint8_t b : bs) text[off + i++] = b;
    };

    // Shifted target offsets
    constexpr uint8_t kEnt = 0x20;
    constexpr uint8_t kCurTime = 0x38;
    constexpr uint8_t kDeltaMult = 0x44;
    constexpr uint32_t kLoopMode = 0xa8;
    constexpr uint32_t kPaused = 0xb1;
    constexpr uint32_t kAnimInst = 0x120;
    constexpr uint32_t kAwp = 0x168;
    constexpr uint32_t kEntSim = 0x110;
    constexpr uint32_t kEntPaused = 0x1f8;
    constexpr uint32_t kInstTime = 0x144;
    constexpr uint32_t kNodeAnim = 0xd8;
    constexpr uint32_t kNodeMode = 0xe8;
    constexpr uint32_t kNodeTime = 0xec;
    constexpr uint8_t kSimTs = 0x58;
    constexpr uint32_t kSimTick = 0xac;
    constexpr uint32_t kSimAccum = 0x284;
    constexpr uint8_t kSimAdj = 0x38;

    size_t rcur = 0x20;
    const uint64_t s_dm = emit_str(rcur, "SetDeltaTimeMultiplier");
    const uint64_t s_awp = emit_str(rcur, "AnimateWhilePaused");
    const uint64_t s_pause = emit_str(rcur, "Pause");
    const uint64_t s_gcat = emit_str(rcur, "GetCurrentAnimationTime");
    const uint64_t s_settime = emit_str(rcur, "SetTime");
    const uint64_t s_isawake = emit_str(rcur, "IsAwake");
    const uint64_t s_frustum = emit_str(rcur, "FrustumCheck");
    const uint64_t s_setts = emit_str(rcur, "SetTimeScale");
    const uint64_t s_getts = emit_str(rcur, "GetTimeScale");
    const uint64_t s_gettick = emit_str(rcur, "GetTick");
    const uint64_t s_prof = emit_str(rcur, "Simulation::luaUpdate");

    // Place synthetic Lua wrappers & C++ callees in .text
    constexpr size_t off_lua_dm = 0x100, off_cpp_dm = 0x180;
    constexpr size_t off_lua_awp = 0x200, off_cpp_awp = 0x280;
    constexpr size_t off_lua_pause = 0x300, off_cpp_pause = 0x380;
    constexpr size_t off_lua_gcat = 0x400, off_cpp_gcat = 0x480;
    constexpr size_t off_lua_settime = 0x500, off_cpp_settime = 0x580;
    constexpr size_t off_lua_isawake = 0x600;
    constexpr size_t off_lua_frustum = 0x680;
    constexpr size_t off_lua_setts = 0x700;
    constexpr size_t off_lua_getts = 0x740;
    constexpr size_t off_lua_gettick = 0x780;

    auto emit_anim_wrapper = [&](size_t lua_off, size_t cpp_off) {
        emit_bytes(lua_off, {0x48, 0x8b, 0x4b, 0x08, 0xe8, 0, 0, 0, 0, 0xc3});
        WriteLE32(text, lua_off + 5, static_cast<uint32_t>(static_cast<int32_t>(cpp_off) - static_cast<int32_t>(lua_off + 9)));
    };
    emit_anim_wrapper(off_lua_dm, off_cpp_dm);
    emit_anim_wrapper(off_lua_awp, off_cpp_awp);
    emit_anim_wrapper(off_lua_pause, off_cpp_pause);
    emit_anim_wrapper(off_lua_gcat, off_cpp_gcat);
    emit_anim_wrapper(off_lua_settime, off_cpp_settime);

    // C++ AnimState methods with shifted offsets
    emit_bytes(off_cpp_dm, {0xf3, 0x0f, 0x10, 0x41, kDeltaMult, 0xc3});
    emit_bytes(off_cpp_awp, {0x38, 0x91, 0, 0, 0, 0, 0xc3});
    WriteLE32(text, off_cpp_awp + 2, kAwp);
    emit_bytes(off_cpp_pause, {0x38, 0x91, 0, 0, 0, 0, 0xc3});
    WriteLE32(text, off_cpp_pause + 2, kPaused);
    emit_bytes(off_cpp_gcat, {
        0x83, 0xb9, 0, 0, 0, 0, 0x01,
        0x48, 0x8b, 0x81, 0, 0, 0, 0,
        0xf3, 0x0f, 0x10, 0x4a, 0x40,
        0xf3, 0x0f, 0x10, 0x41, kCurTime,
        0xc3
    });
    WriteLE32(text, off_cpp_gcat + 2, kLoopMode);
    WriteLE32(text, off_cpp_gcat + 10, kAnimInst);
    emit_bytes(off_cpp_settime, {0xf3, 0x0f, 0x11, 0x43, kCurTime, 0xc3});

    // Entity Lua methods
    emit_bytes(off_lua_isawake, {0x48, 0x8b, 0x01, 0x38, 0x90, 0, 0, 0, 0, 0x0f, 0x94, 0xc2, 0xc3});
    WriteLE32(text, off_lua_isawake + 5, kEntPaused);
    emit_bytes(off_lua_frustum, {0x48, 0x8b, 0x03, 0x48, 0x85, 0xc0, 0x74, 0x10, 0x48, 0x8b, 0x80, 0, 0, 0, 0, 0xc3});
    WriteLE32(text, off_lua_frustum + 11, kEntSim);

    // Sim Lua methods
    emit_bytes(off_lua_setts, {0xc3});
    emit_bytes(off_lua_getts, {0x48, 0x8b, 0x01, 0x66, 0x0f, 0x6e, 0x48, kSimTs, 0xc3});
    emit_bytes(off_lua_gettick, {0x48, 0x8b, 0x01, 0x8b, 0x88, 0, 0, 0, 0, 0xc3});
    WriteLE32(text, off_lua_gettick + 5, kSimTick);

    // Emit 3 separated Lua method tables in .data
    size_t dcur = 0x20;
    emit_lua_entry(dcur, s_dm, kTextVA + off_lua_dm);
    emit_lua_entry(dcur, s_awp, kTextVA + off_lua_awp);
    emit_lua_entry(dcur, s_pause, kTextVA + off_lua_pause);
    emit_lua_entry(dcur, s_gcat, kTextVA + off_lua_gcat);
    emit_lua_entry(dcur, s_settime, kTextVA + off_lua_settime);
    dcur += 0x30;
    emit_lua_entry(dcur, s_isawake, kTextVA + off_lua_isawake);
    emit_lua_entry(dcur, s_frustum, kTextVA + off_lua_frustum);
    dcur += 0x30;
    emit_lua_entry(dcur, s_setts, kTextVA + off_lua_setts);
    emit_lua_entry(dcur, s_getts, kTextVA + off_lua_getts);
    emit_lua_entry(dcur, s_gettick, kTextVA + off_lua_gettick);

    // AnimRenderNode::Render with shifted stack (0x520) & node offsets
    constexpr size_t off_render = 0x800;
    constexpr size_t off_render_dtor = 0x860;
    emit_bytes(off_render, {
        0x40, 0x53, 0x57, 0x41, 0x56, 0x48, 0x81, 0xec, 0x20, 0x05, 0x00, 0x00,
        0x48, 0x8b, 0xd9, 0x48, 0x8b, 0x8a, 0x50, 0x09, 0x00, 0x00,
        0x48, 0x8b, 0xfa, 0x48, 0x8b, 0x49, 0x30,
        0xe8, 0x00, 0x00, 0x00, 0x00,
        0x8b, 0x93, 0, 0, 0, 0,
        0x48, 0x8b, 0x8b, 0, 0, 0, 0,
        0xf3, 0x0f, 0x10, 0x93, 0, 0, 0, 0,
        0xe8, 0x00, 0x00, 0x00, 0x00, 0xc3
    });
    WriteLE32(text, off_render + 36, kNodeMode);
    WriteLE32(text, off_render + 43, kNodeAnim);
    WriteLE32(text, off_render + 51, kNodeTime);
    emit_bytes(off_render_dtor, {0xc3});

    // AnimInstance::QueueRender + AnimRenderNode::ctor referencing vtable
    constexpr size_t off_qr = 0x900;
    constexpr size_t off_qr_neighbor = 0x9c0;
    constexpr size_t off_ctor = 0xa00;
    emit_bytes(off_qr, {
        0x48, 0x89, 0x6c, 0x24, 0x20, 0x48, 0x89, 0x74, 0x24, 0x28, 0x57, 0x48, 0x83, 0xec, 0x30,
        0xf6, 0x81, 0x90, 0x02, 0x00, 0x00, 0x01,
        0x49, 0x8b, 0xf8, 0x48, 0x8b, 0xea, 0x48, 0x8b, 0xf1,
        0x0f, 0x85, 0x80, 0x00, 0x00, 0x00,
        0x48, 0x83, 0xb9, 0xe0, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x84, 0x70, 0x00, 0x00, 0x00,
        0x48, 0x83, 0xb9, 0xe8, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x84, 0x60, 0x00, 0x00, 0x00,
        0xb9, 0x40, 0x02, 0x00, 0x00,
        0x48, 0x89, 0x5c, 0x24, 0x40,
        0xe8, 0x00, 0x00, 0x00, 0x00,
        0x90, 0xe8, 0, 0, 0, 0, 0xc3
    });
    WriteLE32(text, off_qr + 82, static_cast<uint32_t>(static_cast<int32_t>(off_ctor) - static_cast<int32_t>(off_qr + 86)));
    emit_bytes(off_qr_neighbor, {0xc3});

    // AnimState::UpdateImpl & thunks separated by unusual 3 bytes of 0x90 (NO 0xcc!)
    constexpr size_t off_upd_impl = 0xb00;
    constexpr size_t off_upd1 = 0xc00;
    constexpr size_t off_upd2 = 0xc0b; // only 3 bytes gap (0x90, 0x90, 0x90)
    emit_bytes(off_upd1, {0x45, 0x33, 0xc0, 0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90});
    WriteLE32(text, off_upd1 + 4, static_cast<uint32_t>(static_cast<int32_t>(off_upd_impl) - static_cast<int32_t>(off_upd1 + 8)));
    emit_bytes(off_upd2, {0x80, 0xb9, 0, 0, 0, 0, 0x00, 0x41, 0x0f, 0x94, 0xc0, 0xe9, 0, 0, 0, 0});
    WriteLE32(text, off_upd2 + 2, kAwp);
    WriteLE32(text, off_upd2 + 12, static_cast<uint32_t>(static_cast<int32_t>(off_upd_impl) - static_cast<int32_t>(off_upd2 + 16)));

    emit_bytes(off_upd_impl, {
        0x40, 0x53, 0x48, 0x83, 0xec, 0x40,
        0x80, 0xb9, 0, 0, 0, 0, 0x00,
        0x48, 0x8b, 0x41, kEnt,
        0x80, 0xb8, 0, 0, 0, 0, 0x00,
        0x90, 0x90,
        0xf3, 0x0f, 0x11, 0x43, kCurTime,
        0xf3, 0x0f, 0x11, 0x87, 0, 0, 0, 0,
        0xc3
    });
    WriteLE32(text, off_upd_impl + 8, kPaused);
    WriteLE32(text, off_upd_impl + 19, kEntPaused);
    WriteLE32(text, off_upd_impl + 35, kInstTime);

    // Sim::Update with Simulation::luaUpdate anchor and shifted m_simAccum
    constexpr size_t off_sim_upd = 0xd00;
    emit_bytes(off_sim_upd, {
        0xf3, 0x0f, 0x58, 0x83, 0, 0, 0, 0,
        0x0f, 0x2f, 0xc6,
        0xf3, 0x0f, 0x11, 0x83, 0, 0, 0, 0,
        0x48, 0x8d, 0x15, 0, 0, 0, 0,
        0xc3
    });
    WriteLE32(text, off_sim_upd + 4, kSimAccum);
    WriteLE32(text, off_sim_upd + 15, kSimAccum);
    WriteLE32(text, off_sim_upd + 22, static_cast<uint32_t>(static_cast<int64_t>(s_prof) - static_cast<int64_t>(kTextVA + off_sim_upd + 26)));

    // Sim v30 + Sim::~Sim thunk (adj = 0x38) + primary dtor
    constexpr size_t off_sim_thunk = 0xe00;
    constexpr size_t off_sim_v30 = 0xe20;
    constexpr size_t off_sim_dtor = 0xe80;
    emit_bytes(off_sim_thunk, {0x48, 0x83, 0xe9, kSimAdj, 0xe9, 0, 0, 0, 0});
    WriteLE32(text, off_sim_thunk + 5, static_cast<uint32_t>(static_cast<int32_t>(off_sim_dtor) - static_cast<int32_t>(off_sim_thunk + 9)));
    emit_bytes(off_sim_v30, {
        0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57, 0x48, 0x83, 0xec, 0x40,
        0x48, 0x8b, 0xd9, 0x8b, 0x4a, 0x10, 0x83, 0xe9, 0x0a, 0x74, 0x22,
        0x83, 0xf9, 0x01, 0x0f, 0x85, 0x11, 0x00, 0x00, 0x00,
        0x83, 0x7b, 0x78, 0x00, 0x0f, 0x86, 0x22, 0x00, 0x00, 0x00,
        0xc7, 0x44, 0x24, 0x50, 0x0b, 0x00, 0x00, 0x00, 0xc3
    });
    emit_bytes(off_sim_dtor, {0xc3});

    // Vtables in .rdata
    constexpr size_t rvt_render = 0x400;
    WriteLE64(rdata, rvt_render, kTextVA + off_render);
    WriteLE64(rdata, rvt_render + 8, kTextVA + off_render_dtor);

    // Wire AnimRenderNode::ctor lea rax, [rip+rel32] -> rvt_render
    emit_bytes(off_ctor, {0x48, 0x8d, 0x05, 0, 0, 0, 0, 0xc3});
    WriteLE32(text, off_ctor + 3, static_cast<uint32_t>(static_cast<int64_t>(kRdataVA + rvt_render) - static_cast<int64_t>(kTextVA + off_ctor + 7)));

    constexpr size_t rvt_qr = 0x440;
    WriteLE64(rdata, rvt_qr, kTextVA + off_qr);
    WriteLE64(rdata, rvt_qr + 8, kTextVA + off_qr_neighbor);

    constexpr size_t rvt_upd = 0x480;
    WriteLE64(rdata, rvt_upd, kTextVA + off_upd1);

    constexpr size_t rvt_sim = 0x500;
    WriteLE64(rdata, rvt_sim - 8, kTextVA + off_sim_thunk);
    WriteLE64(rdata, rvt_sim, kTextVA + off_sim_v30);
    WriteLE64(rdata, rvt_sim + 8, kTextVA + off_sim_dtor);

    const SectionView tv{text.data(), kTextVA, text.size()};
    const SectionView rv{rdata.data(), kRdataVA, rdata.size()};
    const SectionView dv{data.data(), kDataVA, data.size()};

    Win64ResolvedLayout res{};
    const bool ok = ResolveWin64Layout(tv, rv, dv, res);
    assert(ok);
    assert(res.offsets.anim_state_entity == kEnt);
    assert(res.offsets.anim_state_cur_time == kCurTime);
    assert(res.offsets.anim_state_delta_mult == kDeltaMult);
    assert(res.offsets.anim_state_loop_mode == kLoopMode);
    assert(res.offsets.anim_state_paused == kPaused);
    assert(res.offsets.anim_state_anim_inst == kAnimInst);
    assert(res.offsets.anim_state_animate_while_paused == kAwp);
    assert(res.offsets.entity_sim == kEntSim);
    assert(res.offsets.entity_is_paused == kEntPaused);
    assert(res.offsets.anim_inst_time == kInstTime);
    assert(res.offsets.render_node_anim == kNodeAnim);
    assert(res.offsets.render_node_mode == kNodeMode);
    assert(res.offsets.render_node_time == kNodeTime);
    assert(res.offsets.sim_time_scale == kSimTs);
    assert(res.offsets.sim_tick == kSimTick);
    assert(res.offsets.sim_accum == kSimAccum);
    assert(res.slot_render_va == kRdataVA + rvt_render);
    assert(res.slot_update_va == kRdataVA + rvt_upd);
    assert(res.queue_slot_count == 1u && res.queue_slots_va[0] == kRdataVA + rvt_qr);
    assert(res.render_ctor_vtable_matched);
    assert(res.anim_duration_layout_checked);
    assert(res.sim_sync_ok && res.sim_slot_count == 1u && res.sim_thunk_adj[0] == kSimAdj);

    // Cross-validation negative test: mismatch UpdateImpl m_paused vs Lua Pause -> must reject!
    WriteLE32(text, off_upd_impl + 8, kPaused + 4);
    Win64ResolvedLayout bad{};
    assert(!ResolveWin64Layout(tv, rv, dv, bad));
    assert(!bad.error.empty());

    std::printf("[PASS] Win64 dynamic resolver synthetic shifted-offset & cross-validation test\n");
}

void TestWin64ResolverRealBinary() {
    const char* exe_path = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Don't Starve Together\\bin64\\dontstarve_steam_x64.exe";
    std::FILE* f = std::fopen(exe_path, "rb");
    if (!f) {
        std::printf("[SKIP] Real dontstarve_steam_x64.exe Win64 resolver test (local DST binary not present)\n");
        return;
    }
    std::fseek(f, 0, SEEK_END);
    const long fsize = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    assert(fsize > 4096);
    std::vector<uint8_t> buf(static_cast<size_t>(fsize));
    assert(std::fread(buf.data(), 1, buf.size(), f) == buf.size());
    std::fclose(f);

    uint32_t e_lfanew = 0;
    std::memcpy(&e_lfanew, buf.data() + 0x3c, 4);
    uint16_t num_sec = 0;
    uint16_t opt_size = 0;
    uint64_t image_base = 0;
    std::memcpy(&num_sec, buf.data() + e_lfanew + 6, 2);
    std::memcpy(&opt_size, buf.data() + e_lfanew + 20, 2);
    std::memcpy(&image_base, buf.data() + e_lfanew + 24 + 24, 8);

    SectionView text_view{}, rdata_view{}, data_view{};
    const size_t sec_off = static_cast<size_t>(e_lfanew) + 24u + static_cast<size_t>(opt_size);
    for (uint16_t i = 0; i < num_sec; ++i) {
        const size_t s = sec_off + static_cast<size_t>(i) * 40u;
        char name[9] = {};
        std::memcpy(name, buf.data() + s, 8);
        uint32_t vsize = 0, vaddr = 0, rsize = 0, roff = 0;
        std::memcpy(&vsize, buf.data() + s + 8, 4);
        std::memcpy(&vaddr, buf.data() + s + 12, 4);
        std::memcpy(&rsize, buf.data() + s + 16, 4);
        std::memcpy(&roff, buf.data() + s + 20, 4);
        const size_t avail = std::min<size_t>(rsize, buf.size() - roff);
        SectionView sv{buf.data() + roff, image_base + vaddr, avail};
        if (std::strcmp(name, ".text") == 0) text_view = sv;
        else if (std::strcmp(name, ".rdata") == 0) rdata_view = sv;
        else if (std::strcmp(name, ".data") == 0) data_view = sv;
    }

    Win64ResolvedLayout res{};
    const bool ok = ResolveWin64Layout(text_view, rdata_view, data_view, res);
    if (!ok) {
        std::fprintf(stderr, "ResolveWin64Layout failed on real exe: %s\n", res.error.c_str());
    }
    assert(ok);
    assert(res.render_ctor_vtable_matched);
    assert(res.anim_duration_layout_checked);
    assert(res.sim_sync_ok);
    assert(res.offsets.anim_state_entity == 0x18);
    assert(res.offsets.anim_state_cur_time == 0x28);
    assert(res.offsets.anim_state_delta_mult == 0x2c);
    assert(res.offsets.anim_state_loop_mode == 0x90);
    assert(res.offsets.anim_state_paused == 0x99);
    assert(res.offsets.anim_state_anim_inst == 0xf0);
    assert(res.offsets.anim_state_animate_while_paused == 0x130);
    assert(res.offsets.entity_sim == 0xf0);
    assert(res.offsets.entity_is_paused == 0x1c4);
    assert(res.offsets.anim_inst_time == 0x118);
    assert(res.offsets.render_node_anim == 0xb0);
    assert(res.offsets.render_node_mode == 0xc0);
    assert(res.offsets.render_node_time == 0xc4);
    assert(res.offsets.sim_time_scale == 0x44);
    assert(res.offsets.sim_tick == 0x90);
    assert(res.offsets.sim_accum == 0x238);

    std::printf("[PASS] Real dontstarve_steam_x64.exe dynamic resolution (all 16 offsets + %zu queue slots + %zu sim vtables)\n",
                res.queue_slot_count, res.sim_slot_count);
}

void TestPrecomputedFramePairCache() {
    constexpr float kAngSmall = 0.03f;
    constexpr float kAngBig = 0.78539816f; // 45 deg
    std::vector<DstAnimElement> e0 = {
        // 0: static unchanged bone -> should be skipped from pair.moving
        MakeElement(1, 10, 0, 1.0f, 0.0f, 0.0f, 1.0f, 5.0f, -3.0f),
        // 1: tiny rotation -> PrecompOp::Linear fast-path
        MakeElement(2, 20, 0, 1.0f, 0.0f, 0.0f, 1.0f, 10.0f, 20.0f),
        // 2: large rotation + mirror -> PrecompOp::Polar
        MakeElement(3, 30, 0, 1.0f, 0.0f, 0.0f, -1.0f, -4.0f, 8.0f),
        // 3: jump > 160 -> snapped
        MakeElement(4, 40, 0, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f),
        // 4: reordered element (moved to index 5 in f1)
        MakeElement(5, 50, 0, 1.0f, 0.0f, 0.0f, 1.0f, 12.0f, 4.0f),
    };
    std::vector<DstAnimElement> e1 = {
        MakeElement(1, 10, 0, 1.0f, 0.0f, 0.0f, 1.0f, 5.0f, -3.0f),
        MakeElement(2, 20, 0, std::cos(kAngSmall), std::sin(kAngSmall), -std::sin(kAngSmall), std::cos(kAngSmall), 14.0f, 22.0f),
        MakeElement(3, 30, 0, std::cos(kAngBig), std::sin(kAngBig), std::sin(kAngBig), -std::cos(kAngBig), 6.0f, 16.0f),
        MakeElement(4, 40, 0, 1.0f, 0.0f, 0.0f, 1.0f, 300.0f, 0.0f),
        MakeElement(9, 99, 0, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f), // inserted dummy at index 4
        MakeElement(5, 50, 0, 1.0f, 0.0f, 0.0f, 1.0f, 20.0f, 12.0f),
    };

    DstAnimFrame f0{};
    f0.elems = e0.data();
    f0.num_elems = static_cast<uint32_t>(e0.size());
    DstAnimFrame f1{};
    f1.elems = e1.data();
    f1.num_elems = static_cast<uint32_t>(e1.size());

    DstAnimation fake_anim{};
    FramePairCache cache;
    bool hit = true;
    const PrecomputedFramePair& pair = cache.GetOrBuild(&fake_anim, 0, 1, f0, f1, &hit);
    assert(!hit);
    assert(pair.interp_count == 4u);
    assert(pair.snap_count == 1u);
    assert(pair.moving.size() == 3u); // elem 0 static skipped, elem 3 snapped skipped

    // Second lookup with same (anim, idx0, idx1) must hit regardless of frac!
    bool hit2 = false;
    const PrecomputedFramePair& pair2 = cache.GetOrBuild(&fake_anim, 0, 1, f0, f1, &hit2);
    assert(hit2);
    assert(&pair == &pair2);

    // Compare against reference InterpolateFrameElements across multiple random-like fracs
    const float fracs[] = {0.13f, 0.37f, 0.50f, 0.79f, 0.94f};
    std::vector<DstAnimElement> ref_out(e0.size());
    std::vector<DstAnimElement> fast_out(e0.size());
    for (float frac : fracs) {
        uint32_t ref_i = 0, ref_s = 0;
        InterpolateFrameElements(f0, f1, frac, ref_out.data(), &ref_i, &ref_s);
        EvaluatePrecomputedFramePair(f0, pair2, frac, fast_out.data());
        assert(ref_i == pair2.interp_count);
        assert(ref_s == pair2.snap_count);
        for (size_t k = 0; k < e0.size(); ++k) {
            assert(NearF(HalfToFloat(fast_out[k].m_a), HalfToFloat(ref_out[k].m_a), 2e-3f));
            assert(NearF(HalfToFloat(fast_out[k].m_b), HalfToFloat(ref_out[k].m_b), 2e-3f));
            assert(NearF(HalfToFloat(fast_out[k].m_c), HalfToFloat(ref_out[k].m_c), 2e-3f));
            assert(NearF(HalfToFloat(fast_out[k].m_d), HalfToFloat(ref_out[k].m_d), 2e-3f));
            assert(NearF(HalfToFloat(fast_out[k].tx), HalfToFloat(ref_out[k].tx), 5e-2f));
            assert(NearF(HalfToFloat(fast_out[k].ty), HalfToFloat(ref_out[k].ty), 5e-2f));
        }
    }

    // Clear invalidates cleanly
    cache.Clear();
    bool hit3 = true;
    cache.GetOrBuild(&fake_anim, 0, 1, f0, f1, &hit3);
    assert(!hit3);

    std::printf("[PASS] PrecomputedFramePair + FramePairCache equivalence and hit/invalidation\n");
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
    TestWin64ResolverSyntheticShiftedOffsets();
    TestWin64ResolverRealBinary();
    TestPrecomputedFramePairCache();
    return 0;
}
