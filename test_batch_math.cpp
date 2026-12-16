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
    return 0;
}
