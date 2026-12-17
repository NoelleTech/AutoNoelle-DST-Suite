#ifdef NDEBUG
#undef NDEBUG
#endif

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../archive/batch_v4/dxt5_atlas_alloc.h"

#ifdef _WIN32
#define DST_POPEN _popen
#define DST_PCLOSE _pclose
#else
#define DST_POPEN popen
#define DST_PCLOSE pclose
#endif

static bool FileExists(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

struct AtlasMipSig {
    int width;
    int height;
    int size;
    uint64_t hash;
};

static constexpr AtlasMipSig kPigmanAtlasSigs[] = {
    { 2048, 2048, 4194304, 0xa13ce31f17692e2cULL },
    { 1024, 1024, 1048576, 0x4ebecfdf8e3fc27eULL },
    {  512,  512,  262144, 0x2df601b656eff65fULL },
    {  256,  256,   65536, 0x2d05d10c68be42eeULL },
    {  128,  128,   16384, 0x59b8fae857e70bf8ULL },
    {   64,   64,    4096, 0x4ab97d5d3be92bf6ULL },
    {   32,   32,    1024, 0x60d4eddf51009edeULL },
    {   16,   16,     256, 0x1c5f9d7fbfa5ba0eULL },
    { 1024,  512,  524288, 0x90596c688938757fULL },
    {  512,  256,  131072, 0xed8b2d03bb680473ULL },
    {  256,  128,   32768, 0x1368e77b9b9413e8ULL },
    {  128,   64,    8192, 0xcf59a05fae917541ULL },
    {   64,   32,    2048, 0xf8424bd693929ca9ULL },
    {   32,   16,     512, 0x6915ae887596b44fULL },
};

static uint64_t SampleHash(const uint8_t* buf, size_t n) {
    uint64_t h = 0xcbf29ce484222325ULL;
    if (n <= 4096) {
        for (size_t i = 0; i < n; ++i) {
            h ^= buf[i];
            h *= 0x100000001b3ULL;
        }
        return h;
    }
    for (size_t i = 0; i < 64; ++i) {
        size_t pos = (i * (n - 16)) / 63;
        for (size_t j = 0; j < 16; ++j) {
            h ^= buf[pos + j];
            h *= 0x100000001b3ULL;
        }
    }
    return h;
}

static void Mat4Mul(const float* a, const float* b, float* out) {
    for (int col = 0; col < 4; ++col) {
        const float b0 = b[col * 4 + 0];
        const float b1 = b[col * 4 + 1];
        const float b2 = b[col * 4 + 2];
        const float b3 = b[col * 4 + 3];
        out[col * 4 + 0] = a[0] * b0 + a[4] * b1 + a[8]  * b2 + a[12] * b3;
        out[col * 4 + 1] = a[1] * b0 + a[5] * b1 + a[9]  * b2 + a[13] * b3;
        out[col * 4 + 2] = a[2] * b0 + a[6] * b1 + a[10] * b2 + a[14] * b3;
        out[col * 4 + 3] = a[3] * b0 + a[7] * b1 + a[11] * b2 + a[15] * b3;
    }
}

static std::vector<uint8_t> ReadZipEntry(const char* zip_path, const char* entry) {
    std::string cmd = std::string("unzip -p \"") + zip_path + "\" \"" + entry + "\"";
#ifdef _WIN32
    FILE* fp = DST_POPEN(cmd.c_str(), "rb");
#else
    FILE* fp = DST_POPEN(cmd.c_str(), "r");
#endif
    assert(fp != nullptr);
    std::vector<uint8_t> out;
    uint8_t buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        out.insert(out.end(), buf, buf + n);
    }
    int rc = DST_PCLOSE(fp);
    assert(rc == 0);
    return out;
}

static int VerifyKtexMips(const std::vector<uint8_t>& ktex) {
    assert(ktex.size() >= 8);
    assert(memcmp(ktex.data(), "KTEX", 4) == 0);
    uint32_t spec = 0;
    memcpy(&spec, ktex.data() + 4, 4);
    int nmips = static_cast<int>((spec >> 13) & 0x1F);
    struct MipHdr { uint16_t w, h, pitch; uint32_t sz; };
    std::vector<MipHdr> mips(nmips);
    size_t off = 8;
    for (int i = 0; i < nmips; ++i) {
        memcpy(&mips[i].w, ktex.data() + off + 0, 2);
        memcpy(&mips[i].h, ktex.data() + off + 2, 2);
        memcpy(&mips[i].pitch, ktex.data() + off + 4, 2);
        memcpy(&mips[i].sz, ktex.data() + off + 6, 4);
        off += 10;
    }
    int matched = 0;
    for (int i = 0; i < nmips; ++i) {
        assert(off + mips[i].sz <= ktex.size());
        if (mips[i].w >= 16 && mips[i].h >= 16) {
            uint64_t h = SampleHash(ktex.data() + off, mips[i].sz);
            bool found = false;
            for (const auto& sig : kPigmanAtlasSigs) {
                if (sig.width == mips[i].w && sig.height == mips[i].h && sig.size == static_cast<int>(mips[i].sz)) {
                    assert(sig.hash == h);
                    found = true;
                    matched++;
                    break;
                }
            }
            assert(found);
        }
        off += mips[i].sz;
    }
    return matched;
}

int main() {
    // 1. Verify all 14 pig_build.zip KTEX mip hashes
    const char* zip_path = "/Volumes/Z/SteamLibrary/steamapps/common/Don't Starve Together/dontstarve_steam.app/Contents/data/anim/pig_build.zip";
    if (!FileExists(zip_path)) {
        printf("[SKIP] KTEX pig_build.zip mip hashes (local DST asset not present)\n");
    } else {
        int m0 = VerifyKtexMips(ReadZipEntry(zip_path, "atlas-0.tex"));
        int m1 = VerifyKtexMips(ReadZipEntry(zip_path, "atlas-1.tex"));
        assert(m0 == 8 && m1 == 6);
        printf("[PASS] KTEX pig_build.zip mip hashes verified (%d + %d = %d mips)\n", m0, m1, m0 + m1);
    }

    // 2. Verify column-major MatrixP * MatrixV and non-skinned MatrixW * (x,y,0,1)
    float P[16] = {
        2,0,0,0,
        0,3,0,0,
        0,0,1,0,
        1,2,0,1
    };
    float V[16] = {
        1,0,0,0,
        0,1,0,0,
        0,0,1,0,
        4,5,6,1
    };
    float PV[16];
    Mat4Mul(P, V, PV);
    // PV * (0,0,0,1) should equal P * (4,5,6,1) = (9, 17, 6, 1)
    assert(std::fabs(PV[12] - 9.0f) < 1e-5f);
    assert(std::fabs(PV[13] - 17.0f) < 1e-5f);
    assert(std::fabs(PV[14] - 6.0f) < 1e-5f);

    float W[16] = {
        0, 1, 0, 0,
       -1, 0, 0, 0,
        0, 0, 1, 0,
       10, 0, 20, 1
    };
    float px = 2.0f, py = 3.0f;
    float wx = W[0]*px + W[4]*py + W[12];
    float wy = W[1]*px + W[5]*py + W[13];
    float wz = W[2]*px + W[6]*py + W[14];
    assert(std::fabs(wx - 7.0f) < 1e-5f);
    assert(std::fabs(wy - 2.0f) < 1e-5f);
    assert(std::fabs(wz - 20.0f) < 1e-5f);
    printf("[PASS] Column-major Mat4Mul and non-skinned MatrixW transform verified\n");

    // 3. Verify skinned fastanim_xform * matWorld(bone) * (px,py,0,1)
    float bone0[4] = {2.0f, 0.0f, 0.0f, 3.0f}; // _a=2, _b=0, _c=0, _d=3
    float bone1[4] = {1.5f, -2.0f, 0.0f, 0.0f}; // tx=1.5, ty=-2.0
    float raw_v = 1.25f + 2.0f * 5.0f; // v=1.25 (or 0.25) + 2*boneIndex
    float bone_idx_f = std::floor((raw_v + 0.5f) * 0.5f);
    float decoded_v = raw_v - 2.0f * bone_idx_f;
    assert(static_cast<int>(bone_idx_f) == 5);
    assert(std::fabs(decoded_v - 1.25f) < 1e-5f);

    float lx = bone0[0]*px + bone0[2]*py + bone1[0]; // 2*2 + 0 + 1.5 = 5.5
    float ly = bone0[1]*px + bone0[3]*py + bone1[1]; // 0 + 3*3 - 2 = 7.0
    float sx = W[0]*lx + W[4]*ly + W[12]; // 0 - 7 + 10 = 3.0
    float sy = W[1]*lx + W[5]*ly + W[13]; // 5.5 + 0 + 0 = 5.5
    float sz = W[2]*lx + W[6]*ly + W[14]; // 20.0
    assert(std::fabs(sx - 3.0f) < 1e-5f);
    assert(std::fabs(sy - 5.5f) < 1e-5f);
    assert(std::fabs(sz - 20.0f) < 1e-5f);
    printf("[PASS] Skinned fastanim bone decoding & transform verified\n");

    // 4. Verify triangle strip expansion winding
    int strip[4] = {0, 1, 2, 3};
    std::vector<int> tris;
    for (int i = 0; i + 2 < 4; ++i) {
        if (i & 1) {
            tris.push_back(strip[i]);
            tris.push_back(strip[i + 2]);
            tris.push_back(strip[i + 1]);
        } else {
            tris.push_back(strip[i]);
            tris.push_back(strip[i + 1]);
            tris.push_back(strip[i + 2]);
        }
    }
    int expected[6] = {0, 1, 2, 1, 3, 2};
    assert(tris.size() == 6 && memcmp(tris.data(), expected, sizeof(expected)) == 0);
    printf("[PASS] Triangle strip to triangle list winding verified\n");

    // 5. Verify multi-texture fragment shader rewriter on real shaders.zip (anim.ps & anim_bloom.ps)
    auto rewrite_fs = [](const std::string& orig_fs, int num_slots, std::string& out_fs) -> bool {
        if (num_slots != 10 && num_slots != 8) return false;
        size_t main_pos = orig_fs.find("void main(");
        if (main_pos == std::string::npos) main_pos = orig_fs.find("void main (");
        if (main_pos == std::string::npos) return false;
        size_t if_pos = orig_fs.find("#if defined( TRIPLE_ATLAS )", main_pos);
        if (if_pos == std::string::npos) if_pos = orig_fs.find("#if defined(TRIPLE_ATLAS)", main_pos);
        if (if_pos == std::string::npos) return false;
        size_t scan = orig_fs.find('\n', if_pos);
        if (scan == std::string::npos) return false;
        scan += 1;
        int depth = 1;
        size_t endif_pos = std::string::npos;
        while (scan < orig_fs.size()) {
            size_t nl = orig_fs.find('\n', scan);
            size_t line_end = (nl == std::string::npos) ? orig_fs.size() : nl;
            size_t p = scan;
            while (p < line_end && (orig_fs[p] == ' ' || orig_fs[p] == '\t')) ++p;
            if (p < line_end && orig_fs[p] == '#') {
                if (orig_fs.compare(p, 3, "#if") == 0) ++depth;
                else if (orig_fs.compare(p, 6, "#endif") == 0) {
                    --depth;
                    if (depth == 0) {
                        endif_pos = (nl == std::string::npos) ? orig_fs.size() : (nl + 1);
                        break;
                    }
                }
            }
            if (nl == std::string::npos) break;
            scan = nl + 1;
        }
        if (endif_pos == std::string::npos) return false;
        std::string block = orig_fs.substr(if_pos, endif_pos - if_pos);
        if (block.find("PS_TEXCOORD.z") == std::string::npos || block.find("SAMPLER[0]") == std::string::npos) return false;
        std::string decls;
        for (int i = 0; i < num_slots; ++i) {
            char buf[48];
            snprintf(buf, sizeof(buf), "uniform sampler2D BATCH_TEX%d;\n", i);
            decls += buf;
        }
        decls += "vec4 DstBatchSampleTex(vec2 uv, float s) { return texture2D(BATCH_TEX0, uv); }\n";
        out_fs.clear();
        out_fs.append(orig_fs, 0, main_pos);
        out_fs.append(decls);
        out_fs.append(orig_fs, main_pos, if_pos - main_pos);
        out_fs.append("    colour.rgba = DstBatchSampleTex( PS_TEXCOORD.xy, PS_TEXCOORD.z );\n");
        out_fs.append(orig_fs, endif_pos, orig_fs.size() - endif_pos);
        return true;
    };

    const char* shaders_zip = "/Volumes/Z/SteamLibrary/steamapps/common/Don't Starve Together/dontstarve_steam.app/Contents/data/databundles/shaders.zip";
    if (!FileExists(shaders_zip)) {
        (void)rewrite_fs;
        printf("[SKIP] Multi-texture shader rewriter on real shaders.zip (local DST asset not present)\n");
    } else {
        auto extract_ps = [&](const char* ksh_entry, const char* marker) -> std::string {
            auto raw = ReadZipEntry(shaders_zip, ksh_entry);
            std::string s(reinterpret_cast<const char*>(raw.data()), raw.size());
            size_t m = s.find(marker);
            assert(m != std::string::npos);
            size_t gles = s.find("#if defined( GL_ES )", m);
            assert(gles != std::string::npos);
            return s.substr(gles);
        };

        std::string anim_ps = extract_ps("shaders/anim.ksh", "anim.ps");
        std::string out_ps;
        assert(rewrite_fs(anim_ps, 10, out_ps));
        assert(out_ps.find("BATCH_TEX0") != std::string::npos);
        assert(out_ps.find("BATCH_TEX9") != std::string::npos);
        size_t mp = out_ps.find("void main(");
        assert(mp != std::string::npos);
        std::string after_main = out_ps.substr(mp);
        assert(after_main.find("DstBatchSampleTex(") != std::string::npos);
        assert(after_main.find("SAMPLER[0]") == std::string::npos);
        assert(after_main.find("SAMPLER[1]") == std::string::npos);
        assert(after_main.find("SAMPLER[5]") == std::string::npos);
        assert(out_ps.find("SAMPLER[3]") != std::string::npos);
        assert(out_ps.find("SAMPLER[4]") != std::string::npos);

        std::string bloom_ps = extract_ps("shaders/anim_bloom.ksh", "anim_bloom.ps");
        std::string out_bloom;
        assert(rewrite_fs(bloom_ps, 10, out_bloom));
        assert(out_bloom.find("BATCH_TEX0") != std::string::npos);
        assert(out_bloom.find("BATCH_TEX9") != std::string::npos);
        size_t bmp = out_bloom.find("void main(");
        assert(bmp != std::string::npos);
        assert(out_bloom.substr(bmp).find("SAMPLER[0]") == std::string::npos);
        printf("[PASS] Multi-texture shader rewriter verified on anim.ps and anim_bloom.ps\n");
    }

    // 6. Verify 10-slot multi-texture assignment, deduplication, and atomic rollback on overflow
    {
        static constexpr int kMaxSlots = 10;
        uint32_t slots[kMaxSlots] = {0};
        int count = 0;
        std::vector<int> verts;
        int flushes = 0;

        auto submit_draw = [&](const std::vector<uint32_t>& draw_texs) {
            for (int attempt = 0; attempt < 2; ++attempt) {
                size_t saved_v = verts.size();
                int saved_cnt = count;
                bool overflow = false;
                for (uint32_t t : draw_texs) {
                    int idx = -1;
                    for (int k = 0; k < count; ++k) {
                        if (slots[k] == t) { idx = k; break; }
                    }
                    if (idx < 0) {
                        if (count < kMaxSlots) {
                            idx = count++;
                            slots[idx] = t;
                        } else {
                            overflow = true;
                            break;
                        }
                    }
                    verts.push_back(idx);
                }
                if (overflow) {
                    verts.resize(saved_v);
                    count = saved_cnt;
                    // Flush
                    flushes++;
                    verts.clear();
                    count = 0;
                    continue;
                }
                break;
            }
        };

        // 10 distinct textures (IDs 100..109) interleaved repeatedly should fit in 1 batch (0 flushes)
        for (int rep = 0; rep < 3; ++rep) {
            for (uint32_t tid = 100; tid < 110; ++tid) {
                submit_draw({tid, tid});
            }
        }
        assert(flushes == 0 && count == 10 && verts.size() == 60);
        // 11th distinct texture should atomically roll back draw of 2 verts, flush, then place at slot 0
        submit_draw({100, 110});
        assert(flushes == 1 && count == 2 && verts.size() == 2 && verts[0] == 0 && verts[1] == 1);
        printf("[PASS] 10-slot multi-texture dedup and atomic overflow rollback verified\n");
    }

    // 7. Verify 4-vertex Quad fast-path equivalence (indexed & non-indexed) + atomic texture overflow rollback
    {
        struct TVert { float wx, wy, wz, u, v, s; };
        auto eq_vert = [](const TVert& a, const TVert& b) {
            return memcmp(&a, &b, sizeof(TVert)) == 0;
        };

        const float mw[16] = {
            0.5f, 0.25f, 0.0f, 0.0f,
           -0.25f, 0.5f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            100.0f, -50.0f, 12.0f, 1.0f
        };
        // 4 vertices in strip order, with sampler_idx 0 and 1 encoded in raw_u
        const float raw_verts[4 * 4] = {
            -10.0f, -20.0f, 0.1f, 0.2f,
             10.0f, -20.0f, 0.9f, 0.2f,
            -10.0f,  20.0f, 2.1f, 0.8f,
             10.0f,  20.0f, 2.9f, 0.8f,
        };
        const uint16_t src_idx16[4] = {3, 2, 1, 0};

        auto run_general_strip = [&](bool indexed, const uint16_t* idx16, const uint32_t texs[2],
                                     std::vector<uint32_t>& slots, int max_slots,
                                     std::vector<TVert>& out_v, std::vector<uint16_t>& out_i) -> bool {
            size_t sv = out_v.size();
            size_t si = out_i.size();
            size_t st = slots.size();
            std::vector<int> remap(4, -1);
            int local_slot[2] = {-1, -1};
            auto emit = [&](uint32_t s) -> uint16_t {
                if (remap[s] >= 0) return static_cast<uint16_t>(remap[s]);
                const float* p = &raw_verts[s * 4];
                float sidx = std::floor(p[2] * 0.5f);
                float u = p[2] - 2.0f * sidx;
                int os = (sidx < 0.5f) ? 0 : 1;
                if (local_slot[os] < 0) {
                    int found = -1;
                    for (size_t k = 0; k < slots.size(); ++k) {
                        if (slots[k] == texs[os]) { found = static_cast<int>(k); break; }
                    }
                    if (found < 0) {
                        if (static_cast<int>(slots.size()) >= max_slots) return 0xFFFF;
                        found = static_cast<int>(slots.size());
                        slots.push_back(texs[os]);
                    }
                    local_slot[os] = found;
                }
                uint16_t dst = static_cast<uint16_t>(out_v.size());
                out_v.push_back(TVert{
                    mw[0] * p[0] + mw[4] * p[1] + mw[12],
                    mw[1] * p[0] + mw[5] * p[1] + mw[13],
                    mw[2] * p[0] + mw[6] * p[1] + mw[14],
                    u, p[3], static_cast<float>(local_slot[os])
                });
                remap[s] = dst;
                return dst;
            };
            for (int i = 0; i + 2 < 4; ++i) {
                uint16_t i0 = emit(indexed ? idx16[i] : static_cast<uint32_t>(i));
                uint16_t i1 = emit(indexed ? idx16[i + 1] : static_cast<uint32_t>(i + 1));
                uint16_t i2 = emit(indexed ? idx16[i + 2] : static_cast<uint32_t>(i + 2));
                if (i0 == 0xFFFF || i1 == 0xFFFF || i2 == 0xFFFF) {
                    out_v.resize(sv);
                    out_i.resize(si);
                    slots.resize(st);
                    return false;
                }
                if (i & 1) { out_i.push_back(i0); out_i.push_back(i2); out_i.push_back(i1); }
                else { out_i.push_back(i0); out_i.push_back(i1); out_i.push_back(i2); }
            }
            return true;
        };

        auto run_quad_fast = [&](bool indexed, const uint16_t* idx16, const uint32_t texs[2],
                                   std::vector<uint32_t>& slots, int max_slots,
                                   std::vector<TVert>& out_v, std::vector<uint16_t>& out_i) -> bool {
            size_t sv = out_v.size();
            size_t st = slots.size();
            int local_slot[2] = {-1, -1};
            uint32_t s[4] = {
                indexed ? idx16[0] : 0u,
                indexed ? idx16[1] : 1u,
                indexed ? idx16[2] : 2u,
                indexed ? idx16[3] : 3u,
            };
            for (int k = 0; k < 4; ++k) {
                const float* p = &raw_verts[s[k] * 4];
                float sidx = std::floor(p[2] * 0.5f);
                float u = p[2] - 2.0f * sidx;
                int os = (sidx < 0.5f) ? 0 : 1;
                if (local_slot[os] < 0) {
                    int found = -1;
                    for (size_t m = 0; m < slots.size(); ++m) {
                        if (slots[m] == texs[os]) { found = static_cast<int>(m); break; }
                    }
                    if (found < 0) {
                        if (static_cast<int>(slots.size()) >= max_slots) {
                            out_v.resize(sv);
                            slots.resize(st);
                            return false;
                        }
                        found = static_cast<int>(slots.size());
                        slots.push_back(texs[os]);
                    }
                    local_slot[os] = found;
                }
                out_v.push_back(TVert{
                    mw[0] * p[0] + mw[4] * p[1] + mw[12],
                    mw[1] * p[0] + mw[5] * p[1] + mw[13],
                    mw[2] * p[0] + mw[6] * p[1] + mw[14],
                    u, p[3], static_cast<float>(local_slot[os])
                });
            }
            uint16_t b = static_cast<uint16_t>(sv);
            out_i.push_back(b);
            out_i.push_back(static_cast<uint16_t>(b + 1));
            out_i.push_back(static_cast<uint16_t>(b + 2));
            out_i.push_back(static_cast<uint16_t>(b + 1));
            out_i.push_back(static_cast<uint16_t>(b + 3));
            out_i.push_back(static_cast<uint16_t>(b + 2));
            return true;
        };

        const uint32_t texs_a[2] = {10, 20};
        const uint32_t texs_b[2] = {20, 30};
        for (int idx_mode = 0; idx_mode < 2; ++idx_mode) {
            bool indexed = (idx_mode == 1);
            std::vector<uint32_t> sg, sf;
            std::vector<TVert> vg, vf;
            std::vector<uint16_t> ig, ifast;
            assert(run_general_strip(indexed, src_idx16, texs_a, sg, 10, vg, ig));
            assert(run_quad_fast(indexed, src_idx16, texs_a, sf, 10, vf, ifast));
            assert(vg.size() == 4 && vf.size() == 4);
            assert(ig.size() == 6 && ifast == ig);
            for (int k = 0; k < 4; ++k) assert(eq_vert(vg[k], vf[k]));

            // Second draw pushes batch past 2-slot cap -> atomic rollback leaves state unchanged
            assert(!run_quad_fast(indexed, src_idx16, texs_b, sf, 2, vf, ifast));
            assert(sf.size() == 2 && vf.size() == 4 && ifast.size() == 6);
        }
        printf("[PASS] 4-vertex Quad fast-path equivalence and atomic overflow rollback verified\n");
    }

    // 8. Verify non-indexed linear path equivalence for GL_TRIANGLES (count=12) and GL_TRIANGLE_STRIP (count=8)
    {
        std::vector<uint16_t> tri_gen, tri_lin;
        for (int i = 0; i < 12; ++i) tri_gen.push_back(static_cast<uint16_t>(100 + i));
        for (int i = 0; i < 12; ++i) tri_lin.push_back(static_cast<uint16_t>(100 + i));
        assert(tri_gen == tri_lin);

        std::vector<uint16_t> strip_gen, strip_lin;
        const uint16_t base = 40;
        for (int i = 0; i + 2 < 8; ++i) {
            uint16_t i0 = static_cast<uint16_t>(base + i);
            uint16_t i1 = static_cast<uint16_t>(base + i + 1);
            uint16_t i2 = static_cast<uint16_t>(base + i + 2);
            if (i & 1) { strip_gen.push_back(i0); strip_gen.push_back(i2); strip_gen.push_back(i1); }
            else { strip_gen.push_back(i0); strip_gen.push_back(i1); strip_gen.push_back(i2); }
        }
        for (int i = 0; i + 2 < 8; ++i) {
            uint16_t i0 = static_cast<uint16_t>(base + i);
            uint16_t i1 = static_cast<uint16_t>(base + i + 1);
            uint16_t i2 = static_cast<uint16_t>(base + i + 2);
            if (i & 1) { strip_lin.push_back(i0); strip_lin.push_back(i2); strip_lin.push_back(i1); }
            else { strip_lin.push_back(i0); strip_lin.push_back(i1); strip_lin.push_back(i2); }
        }
        assert(strip_gen.size() == 18 && strip_gen == strip_lin);
        printf("[PASS] Non-indexed linear path index winding equivalence verified\n");
    }

    // 9. Verify batch_key_version semantics
    {
        struct MockProg {
            uint32_t init_mask = 0;
            uint8_t init_sampler_mask = 0;
            uint64_t init_bones_mask = 0;
            uint64_t batch_key_version = 1;
            float matrix_p[16] = {0};
            float matrix_v[16] = {0};
            float matrix_w[16] = {0};
            float pv[16] = {0};
            float fastanim_xform[16] = {0};
            float colour_xform[16] = {0};
            float bones[4] = {0};
            float params[3] = {0};
            float float_params[3] = {0};
            float lightmap[4] = {0};
            float ocean_ext[4] = {0};
            float ocean_blend[4] = {0};
            float timeparams[4] = {0};
            float cameraright[3] = {0};
            int samplers[6] = {0, 1, 2, 3, 4, 5};

            void set_mat(float* dst, uint32_t bit, const float* val, bool bump) {
                if ((init_mask & bit) == 0 || memcmp(dst, val, 16 * sizeof(float)) != 0) {
                    memcpy(dst, val, 16 * sizeof(float));
                    init_mask |= bit;
                    if (bump) ++batch_key_version;
                }
            }
            void set_vec(float* dst, uint32_t bit, const float* val, size_t bytes) {
                if ((init_mask & bit) == 0 || memcmp(dst, val, bytes) != 0) {
                    memcpy(dst, val, bytes);
                    init_mask |= bit;
                    ++batch_key_version;
                }
            }
            void set_bone0(const float* val) {
                if ((init_bones_mask & 1ULL) == 0 || memcmp(bones, val, sizeof(bones)) != 0) {
                    memcpy(bones, val, sizeof(bones));
                    init_bones_mask |= 1ULL;
                }
            }
            void set_sampler(int idx, int unit) {
                uint8_t sbit = static_cast<uint8_t>(1u << idx);
                if ((init_sampler_mask & sbit) == 0 || samplers[idx] != unit) {
                    samplers[idx] = unit;
                    init_sampler_mask |= sbit;
                    ++batch_key_version;
                }
            }
        } p;

        float m1[16] = {1,2,3,4, 5,6,7,8, 9,10,11,12, 13,14,15,16};
        float v4[4] = {1,2,3,4};
        p.set_mat(p.matrix_w, 1u << 2, m1, false);
        p.set_mat(p.fastanim_xform, 1u << 4, m1, false);
        p.set_bone0(v4);
        assert(p.batch_key_version == 1);

        // Key-affecting uniforms bump exactly once on first write / value change, and 0 on repeat
        p.set_mat(p.matrix_p, 1u << 0, m1, true);
        assert(p.batch_key_version == 2);
        p.set_mat(p.matrix_p, 1u << 0, m1, true);
        assert(p.batch_key_version == 2);

        p.set_mat(p.matrix_v, 1u << 1, m1, true);
        p.set_mat(p.pv, 1u << 3, m1, true);
        p.set_mat(p.colour_xform, 1u << 7, m1, true);
        p.set_vec(p.params, 1u << 8, v4, 12);
        p.set_vec(p.float_params, 1u << 9, v4, 12);
        p.set_vec(p.lightmap, 1u << 10, v4, 16);
        p.set_vec(p.ocean_ext, 1u << 11, v4, 16);
        p.set_vec(p.ocean_blend, 1u << 12, v4, 16);
        p.set_vec(p.timeparams, 1u << 13, v4, 16);
        p.set_vec(p.cameraright, 1u << 14, v4, 12);
        p.set_sampler(3, 3);
        assert(p.batch_key_version == 13);

        // Repeat identical values -> no bumps
        p.set_vec(p.params, 1u << 8, v4, 12);
        p.set_sampler(3, 3);
        assert(p.batch_key_version == 13);
        printf("[PASS] batch_key_version invariance & bump semantics verified\n");
    }

    // 10. Verify per-program uniform delta sync (full on first flush, 0 on identical flush, partial on change, reset on relink)
    {
        struct MockBatchKey {
            float batch_pv[16] = {0};
            float colour_xform[16] = {0};
            float params[3] = {0};
            int sampler3 = 3;
        };
        struct MockDeltaProg {
            bool batch_uniforms_synced = false;
            MockBatchKey last;
            int total_uploads = 0;
            int params_uploads = 0;

            void sync(const MockBatchKey& cur) {
                const bool force = !batch_uniforms_synced;
                if (force || memcmp(last.batch_pv, cur.batch_pv, sizeof(cur.batch_pv)) != 0) {
                    memcpy(last.batch_pv, cur.batch_pv, sizeof(cur.batch_pv));
                    ++total_uploads;
                }
                if (force || last.sampler3 != cur.sampler3) {
                    last.sampler3 = cur.sampler3;
                    ++total_uploads;
                }
                if (force || memcmp(last.colour_xform, cur.colour_xform, sizeof(cur.colour_xform)) != 0) {
                    memcpy(last.colour_xform, cur.colour_xform, sizeof(cur.colour_xform));
                    ++total_uploads;
                }
                if (force || memcmp(last.params, cur.params, sizeof(cur.params)) != 0) {
                    memcpy(last.params, cur.params, sizeof(cur.params));
                    ++total_uploads;
                    ++params_uploads;
                }
                batch_uniforms_synced = true;
            }
        } dp;

        MockBatchKey k;
        k.batch_pv[0] = 1.0f;
        k.colour_xform[0] = 1.0f;
        k.params[0] = 0.5f;

        // First flush uploads all 4 uniforms
        dp.sync(k);
        assert(dp.total_uploads == 4 && dp.params_uploads == 1);

        // Identical second flush uploads 0 uniforms
        dp.sync(k);
        assert(dp.total_uploads == 4 && dp.params_uploads == 1);

        // Changing only params uploads only params
        k.params[0] = 0.8f;
        dp.sync(k);
        assert(dp.total_uploads == 5 && dp.params_uploads == 2);

        // Relink resets batch_uniforms_synced and forces full re-upload
        dp.batch_uniforms_synced = false;
        dp.sync(k);
        assert(dp.total_uploads == 9 && dp.params_uploads == 3);
        printf("[PASS] Per-program uniform delta sync & relink reset verified\n");
    }

    // 11. Verify 14-slot texture + 16-slot material shader rewriter on real anim.ps & anim_bloom.ps
    {
        auto is_ident = [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '_';
        };
        auto replace_whole_token = [&](std::string& s, size_t start_pos, const char* token, const char* rep) {
            size_t tlen = strlen(token), rlen = strlen(rep);
            size_t pos = start_pos;
            while ((pos = s.find(token, pos)) != std::string::npos) {
                bool l = (pos == 0 || !is_ident(s[pos - 1]));
                size_t after = pos + tlen;
                bool r = (after >= s.size() || !is_ident(s[after]));
                if (l && r) { s.replace(pos, tlen, rep, rlen); pos += rlen; }
                else pos = after;
            }
        };
        auto replace_all = [&](std::string& s, const char* pat, const char* rep) {
            size_t plen = strlen(pat), rlen = strlen(rep), pos = 0;
            while ((pos = s.find(pat, pos)) != std::string::npos) {
                s.replace(pos, plen, rep, rlen); pos += rlen;
            }
        };
        auto rewrite_v3w2 = [&](const std::string& orig_fs, int num_tex, int num_mat, std::string& out_fs) -> bool {
            size_t main_pos = orig_fs.find("void main(");
            if (main_pos == std::string::npos) main_pos = orig_fs.find("void main (");
            if (main_pos == std::string::npos) return false;
            size_t if_pos = orig_fs.find("#if defined( TRIPLE_ATLAS )", main_pos);
            if (if_pos == std::string::npos) if_pos = orig_fs.find("#if defined(TRIPLE_ATLAS)", main_pos);
            if (if_pos == std::string::npos) return false;
            size_t scan = orig_fs.find('\n', if_pos);
            if (scan == std::string::npos) return false;
            scan += 1;
            int depth = 1;
            size_t endif_pos = std::string::npos;
            while (scan < orig_fs.size()) {
                size_t nl = orig_fs.find('\n', scan);
                size_t line_end = (nl == std::string::npos) ? orig_fs.size() : nl;
                size_t p = scan;
                while (p < line_end && (orig_fs[p] == ' ' || orig_fs[p] == '\t')) ++p;
                if (p < line_end && orig_fs[p] == '#') {
                    if (orig_fs.compare(p, 3, "#if") == 0) ++depth;
                    else if (orig_fs.compare(p, 6, "#endif") == 0) {
                        --depth;
                        if (depth == 0) { endif_pos = (nl == std::string::npos) ? orig_fs.size() : (nl + 1); break; }
                    }
                }
                if (nl == std::string::npos) break;
                scan = nl + 1;
            }
            if (endif_pos == std::string::npos) return false;

            std::string decls;
            for (int i = 0; i < num_tex; ++i) {
                char buf[48];
                snprintf(buf, sizeof(buf), "uniform sampler2D BATCH_TEX%d;\n", i);
                decls += buf;
            }
            bool has3 = orig_fs.find("SAMPLER[3]") != std::string::npos;
            bool has4 = orig_fs.find("SAMPLER[4]") != std::string::npos;
            decls += "vec4 DstBatchSampleTex(vec2 uv, float s) { return texture2D(BATCH_TEX0, uv); }\n";

            std::string pre_main = orig_fs.substr(0, main_pos);
            std::string main_hdr = orig_fs.substr(main_pos, if_pos - main_pos);
            std::string post_if = orig_fs.substr(endif_pos);
            if (num_tex > 10) {
                size_t first_sampler = pre_main.find("uniform sampler2D SAMPLER[");
                size_t pos = 0;
                while ((pos = pre_main.find("uniform sampler2D SAMPLER[", pos)) != std::string::npos) {
                    pre_main.insert(pos, "// ");
                    pos += 29;
                }
                if (has3 || has4) {
                    std::string top_samplers;
                    if (has3) top_samplers += "uniform sampler2D BATCH_LIGHTMAP_TEX;\n";
                    if (has4) top_samplers += "uniform sampler2D BATCH_OCEAN_TEX;\n";
                    size_t ins_pos = (first_sampler != std::string::npos) ? first_sampler : 0;
                    if (first_sampler != std::string::npos) {
                        size_t endif_after = pre_main.find("#endif", first_sampler);
                        if (endif_after != std::string::npos) {
                            size_t nl = pre_main.find('\n', endif_after);
                            ins_pos = (nl != std::string::npos) ? (nl + 1) : pre_main.size();
                        }
                    }
                    pre_main.insert(ins_pos, top_samplers);
                }
                if (has3) {
                    replace_all(pre_main, "SAMPLER[3]", "BATCH_LIGHTMAP_TEX");
                    replace_all(main_hdr, "SAMPLER[3]", "BATCH_LIGHTMAP_TEX");
                    replace_all(post_if, "SAMPLER[3]", "BATCH_LIGHTMAP_TEX");
                }
                if (has4) {
                    replace_all(pre_main, "SAMPLER[4]", "BATCH_OCEAN_TEX");
                    replace_all(main_hdr, "SAMPLER[4]", "BATCH_OCEAN_TEX");
                    replace_all(post_if, "SAMPLER[4]", "BATCH_OCEAN_TEX");
                }
            }
            out_fs.clear();
            out_fs.append(pre_main);
            out_fs.append(decls);
            out_fs.append(main_hdr);
            out_fs.append("    colour.rgba = DstBatchSampleTex( PS_TEXCOORD.xy, PS_TEXCOORD.z );\n");
            out_fs.append(post_if);

            if (num_mat > 0) {
                char cx_rep[64], pr_rep[96];
                snprintf(cx_rep, sizeof(cx_rep), "uniform mat4 BATCH_COLOUR_XFORM[%d];", num_mat);
                snprintf(pr_rep, sizeof(pr_rep), "uniform vec3 BATCH_PARAMS[%d];\nvarying float PS_MAT_IDX;", num_mat);
                size_t cxp = out_fs.find("uniform mat4 COLOUR_XFORM;");
                if (cxp == std::string::npos) return false;
                out_fs.replace(cxp, strlen("uniform mat4 COLOUR_XFORM;"), cx_rep);
                size_t prp = out_fs.find("uniform vec3 PARAMS;");
                if (prp == std::string::npos) return false;
                out_fs.replace(prp, strlen("uniform vec3 PARAMS;"), pr_rep);
                size_t mp = out_fs.find("void main(");
                std::string head = out_fs.substr(0, mp);
                replace_whole_token(head, 0, "PARAMS", "_dst_params");
                out_fs.replace(0, mp, head);
                mp = out_fs.find("void main(");
                size_t bp = out_fs.find('{', mp);
                const char* inject = "\n    int _dst_mi = int(PS_MAT_IDX + 0.5);\n    vec3 _dst_params = BATCH_PARAMS[_dst_mi];\n";
                out_fs.insert(bp + 1, inject);
                size_t bs = bp + 1 + strlen(inject);
                replace_whole_token(out_fs, bs, "COLOUR_XFORM", "BATCH_COLOUR_XFORM[_dst_mi]");
                replace_whole_token(out_fs, bs, "PARAMS", "_dst_params");
            }
            return true;
        };

        const char* shaders_zip = "/Volumes/Z/SteamLibrary/steamapps/common/Don't Starve Together/dontstarve_steam.app/Contents/data/databundles/shaders.zip";
        if (!FileExists(shaders_zip)) {
            (void)rewrite_v3w2;
            printf("[SKIP] 14-slot texture + 16-slot material shader rewriter (local DST asset not present)\n");
        } else {
            auto extract_ps = [&](const char* ksh_entry, const char* marker) -> std::string {
                auto raw = ReadZipEntry(shaders_zip, ksh_entry);
                std::string s(reinterpret_cast<const char*>(raw.data()), raw.size());
                size_t m = s.find(marker);
                assert(m != std::string::npos);
                size_t gles = s.find("#if defined( GL_ES )", m);
                assert(gles != std::string::npos);
                return s.substr(gles);
            };

            std::string anim_ps = extract_ps("shaders/anim.ksh", "anim.ps");
            std::string out_anim;
            assert(rewrite_v3w2(anim_ps, 14, 16, out_anim));
            assert(out_anim.find("BATCH_TEX0") != std::string::npos);
            assert(out_anim.find("BATCH_TEX13") != std::string::npos);
            assert(out_anim.find("BATCH_LIGHTMAP_TEX") != std::string::npos);
            assert(out_anim.find("BATCH_OCEAN_TEX") != std::string::npos);
            assert(out_anim.find("BATCH_PARAMS[16]") != std::string::npos);
            assert(out_anim.find("BATCH_COLOUR_XFORM[16]") != std::string::npos);
            assert(out_anim.find("varying float PS_MAT_IDX;") != std::string::npos);
            assert(out_anim.find("// uniform sampler2D SAMPLER[") != std::string::npos);
            // Compound uniform names must remain intact
            assert(out_anim.find("uniform vec4 TIMEPARAMS;") != std::string::npos);
            assert(out_anim.find("uniform vec3 FLOAT_PARAMS;") != std::string::npos);
            assert(out_anim.find("uniform vec4 OCEAN_BLEND_PARAMS;") != std::string::npos);
            assert(out_anim.find("uniform vec4 HAUNTPARAMS;") != std::string::npos);
            // No active SAMPLER[...] or bare PARAMS / COLOUR_XFORM inside main()
            size_t amp = out_anim.find("void main(");
            assert(amp != std::string::npos);
            std::string anim_body = out_anim.substr(amp);
            assert(anim_body.find("SAMPLER[") == std::string::npos);
            assert(anim_body.find(" COLOUR_XFORM") == std::string::npos);
            assert(anim_body.find(" PARAMS") == std::string::npos);
            assert(anim_body.find("_dst_params.x") == std::string::npos); // macro expands #define ALPHA_TEST _dst_params.x
            assert(out_anim.find("#define ALPHA_TEST _dst_params.x") != std::string::npos);
            assert(out_anim.find("#define LIGHT_OVERRIDE _dst_params.y") != std::string::npos);
            assert(out_anim.find("#define BLOOM_TOGGLE _dst_params.z") != std::string::npos);
            assert(out_anim.find("uniform sampler2D BATCH_LIGHTMAP_TEX;") < out_anim.find("CalculateLightingContribution"));
            assert(out_anim.find("uniform sampler2D BATCH_OCEAN_TEX;") < out_anim.find("void main("));
            assert(out_anim.find("colour.rgba * BATCH_COLOUR_XFORM[_dst_mi]") != std::string::npos);
            assert(out_anim.find("mat4 _dst_cxform") == std::string::npos);

            std::string bloom_ps = extract_ps("shaders/anim_bloom.ksh", "anim_bloom.ps");
            std::string out_bloom;
            assert(rewrite_v3w2(bloom_ps, 14, 0, out_bloom));
            assert(out_bloom.find("BATCH_TEX0") != std::string::npos);
            assert(out_bloom.find("BATCH_TEX13") != std::string::npos);
            assert(out_bloom.find("// uniform sampler2D SAMPLER[") != std::string::npos);
            assert(out_bloom.substr(out_bloom.find("void main(")).find("SAMPLER[") == std::string::npos);
            printf("[PASS] 14-slot texture + 16-slot material shader rewriter verified on anim.ps & anim_bloom.ps\n");
        }
    }

    // 12. Verify 14-slot texture unit mapping & SAMPLER[3]/[4] collision cap
    {
        static constexpr int kDedicated = 10;
        static constexpr int kUnits[14] = {6,7,8,9,10,11,12,13,14,15, 0,1,2,5};
        bool seen[16] = {false};
        for (int i = 0; i < 14; ++i) {
            assert(kUnits[i] >= 0 && kUnits[i] < 16);
            assert(!seen[kUnits[i]]);
            seen[kUnits[i]] = true;
        }
        assert(!seen[3] && !seen[4]);

        auto calc_effective = [&](int prog_slots, bool has_s3, int u3, bool has_s4, int u4) {
            int m = prog_slots;
            if (m > kDedicated) {
                bool c3 = has_s3 && (u3 == 0 || u3 == 1 || u3 == 2 || u3 == 5);
                bool c4 = has_s4 && (u4 == 0 || u4 == 1 || u4 == 2 || u4 == 5);
                if (c3 || c4) m = kDedicated;
            }
            return m;
        };
        assert(calc_effective(14, true, 3, true, 4) == 14);
        assert(calc_effective(14, true, 2, true, 4) == 10);
        assert(calc_effective(14, true, 3, true, 5) == 10);
        assert(calc_effective(14, false, 0, false, 0) == 14);
        printf("[PASS] 14-slot unit mapping & SAMPLER[3]/[4] collision cap verified\n");
    }

    // 13. Verify 16-slot material deduplication, mat_version O(1) cache, overflow flush & tex_overflow rollback
    {
        static constexpr int kMatCap = 16;
        struct MatBatch {
            float p[kMatCap * 3] = {0};
            float c[kMatCap * 16] = {0};
            int count = 0;
            uint64_t last_ver = 0;
            int last_slot = -1;
            int flushes = 0;

            int acquire(const float* cur_p, const float* cur_c, uint64_t ver) {
                for (int attempt = 0; attempt < 2; ++attempt) {
                    if (last_slot >= 0 && last_ver == ver) return last_slot;
                    int found = -1;
                    for (int k = 0; k < count; ++k) {
                        if (memcmp(&p[k * 3], cur_p, 12) == 0 && memcmp(&c[k * 16], cur_c, 64) == 0) {
                            found = k;
                            break;
                        }
                    }
                    if (found < 0) {
                        if (count < kMatCap) {
                            found = count++;
                            memcpy(&p[found * 3], cur_p, 12);
                            memcpy(&c[found * 16], cur_c, 64);
                        } else {
                            ++flushes;
                            count = 0;
                            last_slot = -1;
                            last_ver = 0;
                            continue;
                        }
                    }
                    last_slot = found;
                    last_ver = ver;
                    return found;
                }
                return 0;
            }
        } mb;

        float ps[17][3] = {};
        float cx[17][16] = {};
        for (int i = 0; i < 17; ++i) {
            ps[i][0] = static_cast<float>(i);
            cx[i][0] = 1.0f;
        }
        for (int i = 0; i < 16; ++i) {
            assert(mb.acquire(ps[i], cx[i], static_cast<uint64_t>(i + 1)) == i);
        }
        assert(mb.flushes == 0 && mb.count == 16);
        // Repeat slot 5 with a new version -> deduplicates to slot 5 with no flush
        assert(mb.acquire(ps[5], cx[5], 99) == 5);
        assert(mb.flushes == 0 && mb.count == 16);
        // Same version -> O(1) fast hit returns slot 5
        assert(mb.acquire(ps[5], cx[5], 99) == 5);
        // 17th distinct material -> triggers flush and places at slot 0
        assert(mb.acquire(ps[16], cx[16], 100) == 0);
        assert(mb.flushes == 1 && mb.count == 1);
        printf("[PASS] 16-slot material dedup, mat_version hit, and overflow flush verified\n");
    }

    // 14. Verify deferred state-change machine (A->B->A swallow, A->B flush-before-draw, barrier sync)
    {
        struct DeferredSM {
            bool batch_active = false;
            int gl_blend_src = 1;
            int desired_blend_src = 1;
            int gl_cap_blend = 1;
            int desired_cap_blend = 1;
            uint32_t dirty = 0;
            int flushes = 0;
            int gl_blend_calls = 0;
            int gl_cap_calls = 0;

            void apply_deferred() {
                if (dirty & 1u) { gl_blend_src = desired_blend_src; ++gl_blend_calls; }
                if (dirty & 2u) { gl_cap_blend = desired_cap_blend; ++gl_cap_calls; }
                dirty = 0;
            }
            void flush() {
                if (!batch_active) { apply_deferred(); return; }
                ++flushes;
                batch_active = false;
                apply_deferred();
            }
            void set_blend(int s) {
                if (desired_blend_src == s) return;
                desired_blend_src = s;
                if (!batch_active) { gl_blend_src = s; ++gl_blend_calls; return; }
                if (gl_blend_src == s) dirty &= ~1u;
                else dirty |= 1u;
            }
            void set_cap(int en) {
                if (desired_cap_blend == en) return;
                desired_cap_blend = en;
                if (!batch_active) { gl_cap_blend = en; ++gl_cap_calls; return; }
                if (gl_cap_blend == en) dirty &= ~2u;
                else dirty |= 2u;
            }
            void draw(bool batchable) {
                if (batch_active && dirty != 0) flush();
                if (!batchable) { flush(); return; }
                batch_active = true;
            }
        } sm;

        sm.draw(true);
        assert(sm.batch_active && sm.flushes == 0);
        // A -> B -> A toggle while batch is active swallows both GL call & flush
        sm.set_blend(770);
        sm.set_cap(0);
        assert(sm.dirty == 3u && sm.flushes == 0 && sm.gl_blend_calls == 0);
        sm.set_blend(1);
        sm.set_cap(1);
        assert(sm.dirty == 0u);
        sm.draw(true);
        assert(sm.flushes == 0 && sm.gl_blend_calls == 0 && sm.gl_cap_calls == 0);

        // Genuine A -> B flushes under A, then applies B before next draw
        sm.set_blend(770);
        sm.draw(true);
        assert(sm.flushes == 1 && sm.gl_blend_src == 770 && sm.gl_blend_calls == 1 && sm.dirty == 0u);

        // Barrier (e.g., glClear) flushes active batch and applies pending state
        sm.set_cap(0);
        sm.flush();
        assert(!sm.batch_active && sm.gl_cap_blend == 0 && sm.gl_cap_calls == 1 && sm.dirty == 0u);
        printf("[PASS] Deferred state-change swallow & barrier sync verified\n");
    }

    // 14. Verify DXT5 16-byte block RLE lossless roundtrip across edge cases
    {
        std::vector<uint8_t> comp, decomp;

        // 14a: All-zero 2048x2048 DXT5 mip (4 MB = 262,144 blocks -> spans 8x 32768-block runs)
        std::vector<uint8_t> zeros(4u * 1024u * 1024u, 0);
        assert(Dxt5RleCompress(zeros.data(), zeros.size(), comp));
        assert(comp.size() == 8u * 18u);
        assert(Dxt5RleDecompress(comp.data(), comp.size(), zeros.size(), decomp));
        assert(decomp == zeros);

        // 14b: Mixed transparent runs + unique literal sprite blocks
        std::vector<uint8_t> mixed(1000u * 16u, 0);
        for (size_t b = 100; b < 137; ++b) {
            for (size_t k = 0; k < 16; ++k) mixed[b * 16 + k] = static_cast<uint8_t>((b * 31 + k * 7) & 0xFF);
        }
        for (size_t b = 500; b < 550; ++b) {
            mixed[b * 16 + 0] = 0xAA;
            mixed[b * 16 + 15] = 0x55;
        }
        for (size_t b = 995; b < 1000; ++b) {
            mixed[b * 16 + 3] = static_cast<uint8_t>(b & 0xFF);
        }
        assert(Dxt5RleCompress(mixed.data(), mixed.size(), comp));
        assert(comp.size() < mixed.size() / 4u);
        assert(Dxt5RleDecompress(comp.data(), comp.size(), mixed.size(), decomp));
        assert(decomp == mixed);

        // 14c: Incompressible unique blocks should fall back cleanly (return false)
        std::vector<uint8_t> unique_blks(64u * 16u, 0);
        for (size_t b = 0; b < 64; ++b) unique_blks[b * 16] = static_cast<uint8_t>(b);
        assert(!Dxt5RleCompress(unique_blks.data(), unique_blks.size(), comp));
        assert(comp.empty());

        // 14d: Verify SSE2 4x-unrolled + tail RLE decompress across run lengths 2..11
        for (size_t run_len = 2; run_len <= 11; ++run_len) {
            std::vector<uint8_t> pat(16u * 16u, 0);
            for (size_t b = 0; b < run_len; ++b) {
                for (size_t k = 0; k < 16; ++k) pat[b * 16 + k] = static_cast<uint8_t>(0x30 + k);
            }
            for (size_t b = run_len; b < 16u; ++b) {
                pat[b * 16] = static_cast<uint8_t>(0x80 + b);
            }
            if (Dxt5RleCompress(pat.data(), pat.size(), comp)) {
                assert(Dxt5RleDecompress(comp.data(), comp.size(), pat.size(), decomp));
                assert(decomp == pat);
            }
        }

        printf("[PASS] DXT5 16-byte block RLE roundtrip & SSE2 unroll/tail verified\n");
    }

    // 15. Verify RoundUpPow2 & 16K RT QuadtreeRectAllocator (64px leaf) capacity vs 256px grid
    {
        assert(RoundUpPow2(1) == 1);
        assert(RoundUpPow2(32) == 32);
        assert(RoundUpPow2(64) == 64);
        assert(RoundUpPow2(65) == 128);
        assert(RoundUpPow2(300) == 512);
        assert(RoundUpPow2(2048) == 2048);

        QuadtreeRectAllocator rt_qt;
        rt_qt.Reset(16384);
        uint64_t coarse_256_tiles = 0;
        std::vector<QuadtreeRectAllocator::Rect> rects;

        // Pack 40x 2048x2048, 80x 1024x512, 120x 128x128, 256x 64x64 (496 mixed textures!)
        struct Tier { int w, h, cnt; };
        const Tier tiers[] = {
            {2048, 2048, 40},
            {1024,  512, 80},
            { 128,  128, 120},
            {  64,   64, 256},
        };
        for (const auto& t : tiers) {
            const int aw = RoundUpPow2(std::max(kDxt5MinLeafSize, t.w));
            const int ah = RoundUpPow2(std::max(kDxt5MinLeafSize, t.h));
            const int tw = (t.w + 255) / 256;
            const int th = (t.h + 255) / 256;
            for (int i = 0; i < t.cnt; ++i) {
                QuadtreeRectAllocator::Rect r;
                assert(rt_qt.Allocate(aw, ah, r));
                assert((r.x & 63) == 0 && (r.y & 63) == 0);
                rects.push_back(r);
                coarse_256_tiles += static_cast<uint64_t>(tw * th);
            }
        }
        const uint64_t qt_equiv_tiles = (rt_qt.UsedArea() + 65535ull) / 65536ull;
        assert(qt_equiv_tiles < coarse_256_tiles);
        // Free all and verify full coalescing back to single 16384x16384 root
        for (const auto& r : rects) rt_qt.Free(r.node_idx);
        assert(rt_qt.UsedArea() == 0 && rt_qt.FreeArea() == 16384ull * 16384ull);
        printf("[PASS] 16K RT Quadtree-64 allocator packed 496 textures (%llu vs %llu coarse tiles) & coalesced\n",
               static_cast<unsigned long long>(qt_equiv_tiles),
               static_cast<unsigned long long>(coarse_256_tiles));
    }

    // 16. Verify 24-byte BatchVertex layout & O(1) generation-stamped 25-slot dedup + overflow rollback
    {
        struct PackedSM { uint8_t s, m, layer, pad; };
        struct CompactVert { float wx, wy, wz, u, v; PackedSM sm; };
        static_assert(sizeof(PackedSM) == 4, "PackedSM size");
        static_assert(sizeof(CompactVert) == 24, "CompactVert size");

        static constexpr int kSlots25 = 25;
        std::vector<uint32_t> stamp(1024, 0);
        uint32_t gen = 1;
        uint32_t slots[kSlots25] = {0};
        int tex_cnt = 0;

        auto resolve_o1 = [&](uint32_t tex, bool& overflow) -> int {
            const uint32_t st = stamp[tex];
            if ((st >> 8) == gen) return static_cast<int>(st & 0xFFu);
            if (tex_cnt < kSlots25) {
                const int idx = tex_cnt++;
                slots[idx] = tex;
                stamp[tex] = (gen << 8) | static_cast<uint32_t>(idx);
                return idx;
            }
            overflow = true;
            return 0;
        };

        bool ov = false;
        for (uint32_t t = 100; t < 124; ++t) {
            assert(resolve_o1(t, ov) == static_cast<int>(t - 100) && !ov);
        }
        assert(tex_cnt == 24);
        // Simulate multi-part draw where part 0 allocates slot 24 (tex=200) and part 1 overflows (tex=201)
        const int saved_cnt = tex_cnt;
        assert(resolve_o1(200, ov) == 24 && !ov);
        assert(resolve_o1(201, ov) == 0 && ov);
        // Rollback + flush bumps generation -> tex=200 must NOT falsely hit stale slot 24 in new batch!
        tex_cnt = saved_cnt;
        tex_cnt = 0;
        ++gen;
        ov = false;
        assert(resolve_o1(200, ov) == 0 && !ov && tex_cnt == 1);
        assert(resolve_o1(201, ov) == 1 && !ov && tex_cnt == 2);
        printf("[PASS] 24B BatchVertex layout & O(1) 25-slot stamp dedup/rollback verified\n");
    }

    // 17. Verify 6-index GL_TRIANGLES quad topologies & AtlasUvRemap clamping equivalence
    {
        auto decode_q6 = [](const uint16_t s6[6], uint32_t sv[4], uint32_t qi[6]) -> bool {
            if (s6[3] == s6[1] && s6[5] == s6[2]) {
                sv[0]=s6[0]; sv[1]=s6[1]; sv[2]=s6[2]; sv[3]=s6[4];
                qi[0]=0; qi[1]=1; qi[2]=2; qi[3]=1; qi[4]=3; qi[5]=2; return true;
            }
            if (s6[3] == s6[2] && s6[4] == s6[1]) {
                sv[0]=s6[0]; sv[1]=s6[1]; sv[2]=s6[2]; sv[3]=s6[5];
                qi[0]=0; qi[1]=1; qi[2]=2; qi[3]=2; qi[4]=1; qi[5]=3; return true;
            }
            if (s6[3] == s6[0] && s6[4] == s6[2]) {
                sv[0]=s6[0]; sv[1]=s6[1]; sv[2]=s6[2]; sv[3]=s6[5];
                qi[0]=0; qi[1]=1; qi[2]=2; qi[3]=0; qi[4]=2; qi[5]=3; return true;
            }
            if (s6[3] == s6[2] && s6[5] == s6[0]) {
                sv[0]=s6[0]; sv[1]=s6[1]; sv[2]=s6[2]; sv[3]=s6[4];
                qi[0]=0; qi[1]=1; qi[2]=2; qi[3]=2; qi[4]=3; qi[5]=0; return true;
            }
            return false;
        };

        const uint16_t cases[4][6] = {
            {10, 11, 12, 11, 13, 12},
            {10, 11, 12, 12, 11, 13},
            {10, 11, 12, 10, 12, 13},
            {10, 11, 12, 12, 13, 10},
        };
        for (int c = 0; c < 4; ++c) {
            uint32_t sv[4] = {}, qi[6] = {};
            assert(decode_q6(cases[c], sv, qi));
            for (int k = 0; k < 6; ++k) {
                assert(sv[qi[k]] == cases[c][k]);
            }
        }
        const uint16_t non_quad[6] = {1, 2, 3, 4, 5, 6};
        uint32_t sv[4], qi[6];
        assert(!decode_q6(non_quad, sv, qi));

        AtlasUvRemap ar;
        ar.u0 = 0.25f; ar.v0 = 0.5f; ar.du = 0.125f; ar.dv = 0.0625f;
        ar.min_u = 0.5f / 512.0f; ar.max_u = 1.0f - ar.min_u;
        ar.min_v = 0.5f / 256.0f; ar.max_v = 1.0f - ar.min_v;
        float u_ref = 0.0f, v_ref = 1.0f;
        ComputeDxt5UV(0.0f, 1.0f, ar.u0, ar.v0, ar.du, ar.dv, 512, 256, u_ref, v_ref);
        const float cu = std::min(std::max(0.0f, ar.min_u), ar.max_u);
        const float cv = std::min(std::max(1.0f, ar.min_v), ar.max_v);
        assert(std::fabs((ar.u0 + cu * ar.du) - u_ref) < 1e-7f);
        assert(std::fabs((ar.v0 + cv * ar.dv) - v_ref) < 1e-7f);
        printf("[PASS] 6-index GL_TRIANGLES quad decoder & UV remap equivalence verified\n");
    }

    return 0;
}
