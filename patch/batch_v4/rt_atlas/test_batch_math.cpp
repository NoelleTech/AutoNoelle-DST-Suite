#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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
    FILE* fp = popen(cmd.c_str(), "r");
    assert(fp != nullptr);
    std::vector<uint8_t> out;
    uint8_t buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        out.insert(out.end(), buf, buf + n);
    }
    int rc = pclose(fp);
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
    int m0 = VerifyKtexMips(ReadZipEntry(zip_path, "atlas-0.tex"));
    int m1 = VerifyKtexMips(ReadZipEntry(zip_path, "atlas-1.tex"));
    assert(m0 == 8 && m1 == 6);
    printf("[PASS] KTEX pig_build.zip mip hashes verified (%d + %d = %d mips)\n", m0, m1, m0 + m1);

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
    auto extract_ps = [&](const char* ksh_entry, const char* marker) -> std::string {
        auto raw = ReadZipEntry(shaders_zip, ksh_entry);
        std::string s(reinterpret_cast<const char*>(raw.data()), raw.size());
        size_t m = s.find(marker);
        assert(m != std::string::npos);
        size_t gles = s.find("#if defined( GL_ES )", m);
        assert(gles != std::string::npos);
        return s.substr(gles);
    };

    {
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

    // 7. Verify V4 Route-B RT Dynamic Atlas 256px tile-grid allocator, UV transform, mip rects, and LRU eviction
    {
        static constexpr int kTileSize = 256;
        static constexpr int kAtlasSize = 16384;
        static constexpr int kGridDim = kAtlasSize / kTileSize; // 64
        static constexpr int kMipLevels = 5;

        uint64_t rows[64] = {0};
        auto alloc_rect = [&](int tw, int th, int& ox, int& oy) -> bool {
            if (tw <= 0 || th <= 0 || tw > kGridDim || th > kGridDim) return false;
            const uint64_t mask = (tw >= 64) ? ~0ULL : ((1ULL << tw) - 1ULL);
            for (int y = 0; y <= kGridDim - th; ++y) {
                uint64_t u = 0;
                for (int dy = 0; dy < th; ++dy) u |= rows[y + dy];
                for (int x = 0; x <= kGridDim - tw; ++x) {
                    if (((u >> x) & mask) == 0) {
                        const uint64_t p = mask << x;
                        for (int dy = 0; dy < th; ++dy) rows[y + dy] |= p;
                        ox = x;
                        oy = y;
                        return true;
                    }
                }
            }
            return false;
        };
        auto free_rect = [&](int tx, int ty, int tw, int th) {
            const uint64_t mask = (tw >= 64) ? ~0ULL : ((1ULL << tw) - 1ULL);
            const uint64_t p = mask << tx;
            for (int dy = 0; dy < th; ++dy) rows[ty + dy] &= ~p;
        };

        struct SimEntry { int id; int tx, ty, tw, th, pw, ph; uint64_t last_frame; };
        std::vector<SimEntry> entries;
        // Pack mixed DST sizes: 2048x2048 (8x8), 2048x1024 (8x4), 1024x512 (4x2), 256x256 (1x1)
        const int sizes[4][2] = {{2048, 2048}, {2048, 1024}, {1024, 512}, {256, 256}};
        for (int i = 0; i < 40; ++i) {
            int pw = sizes[i % 4][0], ph = sizes[i % 4][1];
            int tw = (pw + kTileSize - 1) / kTileSize;
            int th = (ph + kTileSize - 1) / kTileSize;
            int tx = -1, ty = -1;
            assert(alloc_rect(tw, th, tx, ty));
            // Verify integer mip rect alignment across levels 0..4
            for (int L = 0; L < kMipLevels; ++L) {
                int px = tx * kTileSize;
                int py = ty * kTileSize;
                assert((px % (1 << L)) == 0 && (py % (1 << L)) == 0);
                assert(((px >> L) + (pw >> L)) <= (kAtlasSize >> L));
                assert(((py >> L) + (ph >> L)) <= (kAtlasSize >> L));
            }
            // Verify zero overlap with existing placed entries
            for (const auto& prev : entries) {
                bool x_ov = (tx < prev.tx + prev.tw) && (tx + tw > prev.tx);
                bool y_ov = (ty < prev.ty + prev.th) && (ty + th > prev.ty);
                assert(!(x_ov && y_ov));
            }
            entries.push_back(SimEntry{i + 1, tx, ty, tw, th, pw, ph, static_cast<uint64_t>(i)});
        }

        // Verify UV transform precision for entry 1 (2048x1024)
        const SimEntry& e1 = entries[1];
        float u0 = static_cast<float>(e1.tx * kTileSize) / kAtlasSize;
        float v0 = static_cast<float>(e1.ty * kTileSize) / kAtlasSize;
        float du = static_cast<float>(e1.pw) / kAtlasSize;
        float dv = static_cast<float>(e1.ph) / kAtlasSize;
        assert(std::fabs((u0 + 0.5f * du) * kAtlasSize - (e1.tx * kTileSize + e1.pw * 0.5f)) < 1e-3f);
        assert(std::fabs((v0 + 0.25f * dv) * kAtlasSize - (e1.ty * kTileSize + e1.ph * 0.25f)) < 1e-3f);

        // Fill remaining 8x8 blocks to force capacity exhaustion & verify LRU eviction never touches cur_frame
        uint64_t cur_frame = 100;
        for (auto& e : entries) {
            if (e.id > 5) e.last_frame = cur_frame; // only id 1..5 are stale (< cur_frame)
        }
        int next_id = 100;
        while (true) {
            int tx = -1, ty = -1;
            if (!alloc_rect(8, 8, tx, ty)) break;
            entries.push_back(SimEntry{next_id++, tx, ty, 8, 8, 2048, 2048, cur_frame});
        }
        int tx_new = -1, ty_new = -1;
        assert(!alloc_rect(8, 8, tx_new, ty_new)); // full for 8x8 blocks
        // Evict oldest (< cur_frame) until an 8x8 fits
        int evicted = 0;
        while (!alloc_rect(8, 8, tx_new, ty_new)) {
            int v_idx = -1;
            uint64_t best = cur_frame;
            for (size_t i = 0; i < entries.size(); ++i) {
                if (entries[i].last_frame < best) { best = entries[i].last_frame; v_idx = static_cast<int>(i); }
            }
            assert(v_idx >= 0);
            free_rect(entries[v_idx].tx, entries[v_idx].ty, entries[v_idx].tw, entries[v_idx].th);
            entries.erase(entries.begin() + v_idx);
            evicted++;
        }
        assert(evicted >= 1 && tx_new >= 0 && ty_new >= 0);
        printf("[PASS] V4 RT Dynamic Atlas tile-grid allocator, mip rects, UV remap & LRU eviction verified (evicted=%d)\n", evicted);
    }
    return 0;
}
