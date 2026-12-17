#pragma once

#include "dxt5_atlas_alloc.h"
#include "../../src/platform/gl_api.h"
#include "../../src/platform/host.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace dst::batch::v4 {

using namespace dst::gl;
using dst::host::LogMsg;

static constexpr GLuint kAtlasFastTexSlots = 65536;
static constexpr int kDxt5MaxPages = 12;
static constexpr int kDxt5DefaultPages = 6;
static constexpr size_t kDxt5CpuMirrorMaxBytes = 2048ull * 1024ull * 1024ull;
static constexpr size_t kDxt5CpuMirrorRawThresholdBytes = 768ull * 1024ull * 1024ull;
static constexpr int kDxt5MaxUploadsPerFrame = 8;
static constexpr size_t kDxt5MaxUploadBytesPerFrame = 6ull * 1024ull * 1024ull;
static constexpr uint64_t kDxt5HotDrawThreshold = 4;
static constexpr uint32_t kDxt5HotStreakThreshold = 2;
static constexpr uint64_t kDxt5HotProtectFrames = 90;
static constexpr uint64_t kDxt5EvictGraceFrames = 240;

static constexpr int kRtAtlasTileSize = 256;
static constexpr int kRtAtlasMipLevels = 5;
static constexpr int kRtMaxBlitsPerFrame = 6;
static constexpr uint64_t kRtHotProtectFrames = 90;
static constexpr uint64_t kRtEvictGraceFrames = 240;

inline bool IsGlEs2Version(const char* ver) {
    return ver != nullptr && std::strncmp(ver, "OpenGL ES 2.", 12) == 0;
}

inline bool IsGlEs3OrNewer(const char* ver) {
    if (!ver || std::strncmp(ver, "OpenGL ES ", 10) != 0) return false;
    const char major = ver[10];
    return (major >= '3' && major <= '9');
}

inline int ParseAtlasEnvInt(const char* name, int def_val) {
    std::string val = dst::host::GetEnv(name);
    if (val.empty()) return def_val;
    char* endp = nullptr;
    long v = std::strtol(val.c_str(), &endp, 10);
    if (endp == val.c_str()) return def_val;
    return static_cast<int>(v);
}

inline void DrainGlErrors() {
    if (!real_glGetError) return;
    for (int i = 0; i < 32; ++i) {
        if (real_glGetError() == GL_NO_ERROR) break;
    }
}

// -----------------------------------------------------------------------------
// Shared Lock-Free Texture Generation + Metadata + DXT5 CPU Mirror Pool
// -----------------------------------------------------------------------------

struct TextureMeta {
    int width = 0;
    int height = 0;
    int max_mip_seen = 0;
    uint32_t generation = 0;
    bool level0_seen = false;
    bool is_fbo_target = false;
    // Cold-path diagnostic info for DXT5 atlas rejection analysis
    GLenum last_fmt = 0;
    uint32_t seen_mip_mask = 0;
    uint8_t upload_kind = 0; // 1=TexImg, 2=CompImg, 3=CompSub0, 4=CompSubXY, 5=TexSub, 6=FBO, 7=MirEvict
    uint8_t mir_evicted = 0;

    bool HasFullMipChain() const {
        if (width <= 0 || height <= 0) return false;
        const int max_dim = std::max(width, height);
        int req_levels = 1;
        while ((max_dim >> req_levels) > 0 && req_levels < 16) {
            ++req_levels;
        }
        if (req_levels >= 31) return false;
        const uint32_t need_mask = (1u << req_levels) - 1u;
        return (seen_mip_mask & need_mask) == need_mask;
    }
};

struct Dxt5CpuMirror {
    int base_w = 0;
    int base_h = 0;
    uint32_t mip_mask = 0;
    uint32_t generation = 0;
    uint64_t last_seq = 0;
    size_t total_bytes = 0;
    size_t raw_total_bytes = 0;
    bool eligible = false;
    bool mip_rle[kDxt5MipLevels] = {false, false, false, false, false};
    size_t mip_raw_bytes[kDxt5MipLevels] = {0, 0, 0, 0, 0};
    std::vector<uint8_t> mips[kDxt5MipLevels];
};

struct SharedTexTracking {
    std::mutex mutex;
    std::array<std::atomic<uint32_t>, kAtlasFastTexSlots> gen_fast{};
    std::unordered_map<GLuint, uint32_t> gen_overflow;

    std::array<TextureMeta, kAtlasFastTexSlots> meta_fast{};
    std::unordered_map<GLuint, TextureMeta> meta_overflow;

    std::unordered_map<GLuint, std::shared_ptr<Dxt5CpuMirror>> dxt5_mirrors;
    size_t dxt5_mirror_bytes = 0;
    uint64_t dxt5_mirror_seq = 0;

    inline uint32_t GetTexGenLockFree(GLuint tex) {
        if (tex == 0) return 0u;
        if (tex < kAtlasFastTexSlots) {
            return gen_fast[tex].load(std::memory_order_relaxed);
        }
        std::lock_guard<std::mutex> lk(mutex);
        auto it = gen_overflow.find(tex);
        return (it != gen_overflow.end()) ? it->second : 0u;
    }

    inline uint32_t BumpTexGenLocked(GLuint tex) {
        if (tex < kAtlasFastTexSlots) {
            return gen_fast[tex].fetch_add(1u, std::memory_order_relaxed) + 1u;
        }
        return ++gen_overflow[tex];
    }

    inline TextureMeta* GetMetaMutableLocked(GLuint tex) {
        if (tex < kAtlasFastTexSlots) return &meta_fast[tex];
        return &meta_overflow[tex];
    }

    TextureMeta LookupMeta(GLuint tex) {
        if (tex == 0) return TextureMeta{};
        std::lock_guard<std::mutex> lk(mutex);
        if (tex < kAtlasFastTexSlots) return meta_fast[tex];
        auto it = meta_overflow.find(tex);
        return (it != meta_overflow.end()) ? it->second : TextureMeta{};
    }

    void EraseDxt5MirrorLocked(GLuint tex) {
        auto it = dxt5_mirrors.find(tex);
        if (it != dxt5_mirrors.end()) {
            if (dxt5_mirror_bytes >= it->second->total_bytes) {
                dxt5_mirror_bytes -= it->second->total_bytes;
            } else {
                dxt5_mirror_bytes = 0;
            }
            dxt5_mirrors.erase(it);
        }
    }

    void EvictMirrorBudgetLocked(GLuint protect_tex) {
        while (dxt5_mirror_bytes > kDxt5CpuMirrorMaxBytes) {
            GLuint victim = 0;
            uint64_t oldest_seq = UINT64_MAX;
            for (const auto& kv : dxt5_mirrors) {
                if (kv.first == protect_tex) continue;
                if (kv.second->last_seq < oldest_seq) {
                    oldest_seq = kv.second->last_seq;
                    victim = kv.first;
                }
            }
            if (victim == 0) break;
            TextureMeta* vm = GetMetaMutableLocked(victim);
            vm->mir_evicted = 1;
            EraseDxt5MirrorLocked(victim);
        }
    }

    void StoreMirrorMipLocked(Dxt5CpuMirror& m, int level, const void* data, size_t raw_bytes) {
        m.mip_raw_bytes[level] = raw_bytes;
        const bool use_rle = (dxt5_mirror_bytes >= kDxt5CpuMirrorRawThresholdBytes);
        if (use_rle && Dxt5RleCompress(static_cast<const uint8_t*>(data), raw_bytes, m.mips[level])) {
            m.mip_rle[level] = true;
        } else {
            m.mip_rle[level] = false;
            m.mips[level].resize(raw_bytes);
            std::memcpy(m.mips[level].data(), data, raw_bytes);
        }
    }

    void OnTexImage2D(GLuint tex, GLint level, GLsizei w, GLsizei h, bool has_data) {
        if (tex == 0) return;
        std::lock_guard<std::mutex> lk(mutex);
        const uint32_t gen = BumpTexGenLocked(tex);
        EraseDxt5MirrorLocked(tex);
        TextureMeta* m = GetMetaMutableLocked(tex);
        if (level == 0) {
            m->width = static_cast<int>(w);
            m->height = static_cast<int>(h);
            m->max_mip_seen = 0;
            m->level0_seen = (has_data && w > 0 && h > 0);
            m->seen_mip_mask = has_data ? 1u : 0u;
            m->upload_kind = 1;
            m->mir_evicted = 0;
        } else {
            if (level > m->max_mip_seen) m->max_mip_seen = static_cast<int>(level);
            if (level > 0 && level < 32 && has_data) m->seen_mip_mask |= (1u << level);
        }
        m->generation = gen;
    }

    void OnTexSubImage2D(GLuint tex, GLint level, GLsizei w, GLsizei h) {
        if (tex == 0) return;
        std::lock_guard<std::mutex> lk(mutex);
        const uint32_t gen = BumpTexGenLocked(tex);
        EraseDxt5MirrorLocked(tex);
        TextureMeta* m = GetMetaMutableLocked(tex);
        if (level == 0 && w > 0 && h > 0) {
            m->level0_seen = true;
        }
        m->upload_kind = 5;
        m->generation = gen;
    }

    void OnCompressedTexImage2D(GLuint tex, GLint level, GLenum internalformat,
                                GLsizei width, GLsizei height, GLsizei imageSize,
                                const GLvoid* data, bool is_dxt5_resident,
                                uint8_t kind_tag = 2) {
        if (tex == 0) return;
        std::lock_guard<std::mutex> lk(mutex);

        TextureMeta* meta = GetMetaMutableLocked(tex);
        meta->last_fmt = internalformat;
        meta->upload_kind = kind_tag;
        if (level >= 0 && level < 32 && data != nullptr) {
            meta->seen_mip_mask |= (1u << level);
        }
        if (level == 0) {
            const uint32_t gen = BumpTexGenLocked(tex);
            meta->width = static_cast<int>(width);
            meta->height = static_cast<int>(height);
            meta->max_mip_seen = 0;
            meta->level0_seen = (data != nullptr && width > 0 && height > 0);
            meta->seen_mip_mask = (data != nullptr) ? 1u : 0u;
            meta->mir_evicted = 0;
            meta->generation = gen;

            EraseDxt5MirrorLocked(tex);
            if (internalformat == GL_COMPRESSED_RGBA_S3TC_DXT5_EXT &&
                data != nullptr &&
                IsEligibleDxt5Dim(width, height, 8192) &&
                imageSize > 0 &&
                static_cast<size_t>(imageSize) == Dxt5MipBytes(width, height)) {
                auto m = std::make_shared<Dxt5CpuMirror>();
                m->base_w = width;
                m->base_h = height;
                m->mip_mask = 1u;
                m->generation = gen;
                m->last_seq = ++dxt5_mirror_seq;
                const size_t raw_bytes = static_cast<size_t>(imageSize);
                StoreMirrorMipLocked(*m, 0, data, raw_bytes);
                m->total_bytes = m->mips[0].size();
                m->raw_total_bytes = raw_bytes;
                dxt5_mirror_bytes += m->total_bytes;
                dxt5_mirrors.emplace(tex, std::move(m));
                EvictMirrorBudgetLocked(tex);
            }
            return;
        }

        if (level > meta->max_mip_seen) {
            meta->max_mip_seen = static_cast<int>(level);
        }

        if (level >= 1 && level < kDxt5MipLevels) {
            auto it = dxt5_mirrors.find(tex);
            if (is_dxt5_resident || (it != dxt5_mirrors.end() && it->second->eligible)) {
                const uint32_t gen = BumpTexGenLocked(tex);
                meta->generation = gen;
                EraseDxt5MirrorLocked(tex);
                return;
            }
            if (it == dxt5_mirrors.end()) {
                meta->generation = BumpTexGenLocked(tex);
                return;
            }
            Dxt5CpuMirror& m = *it->second;
            const int exp_w = std::max(1, m.base_w >> level);
            const int exp_h = std::max(1, m.base_h >> level);
            if (internalformat != GL_COMPRESSED_RGBA_S3TC_DXT5_EXT ||
                data == nullptr ||
                width != exp_w || height != exp_h ||
                imageSize <= 0 ||
                static_cast<size_t>(imageSize) != Dxt5MipBytes(exp_w, exp_h)) {
                EraseDxt5MirrorLocked(tex);
                return;
            }
            const size_t raw_bytes = static_cast<size_t>(imageSize);
            const size_t prev_bytes = m.mips[level].size();
            const size_t prev_raw = m.mip_raw_bytes[level];
            StoreMirrorMipLocked(m, level, data, raw_bytes);
            const size_t new_bytes = m.mips[level].size();
            m.total_bytes = m.total_bytes - prev_bytes + new_bytes;
            m.raw_total_bytes = m.raw_total_bytes - prev_raw + raw_bytes;
            dxt5_mirror_bytes = dxt5_mirror_bytes - prev_bytes + new_bytes;
            m.mip_mask |= (1u << level);
            m.eligible = ((m.mip_mask & 0x1Fu) == 0x1Fu);
            m.last_seq = ++dxt5_mirror_seq;
            EvictMirrorBudgetLocked(tex);
        }
    }

    void OnCompressedTexSubImage2D(GLuint tex, GLint level, GLint xoffset, GLint yoffset,
                                   GLsizei width, GLsizei height, GLenum format,
                                   GLsizei imageSize, const GLvoid* data, bool is_dxt5_resident) {
        if (xoffset == 0 && yoffset == 0 && data != nullptr) {
            OnCompressedTexImage2D(tex, level, format, width, height, imageSize, data, is_dxt5_resident, 3);
        } else {
            if (tex != 0) {
                std::lock_guard<std::mutex> lk(mutex);
                const uint32_t gen = BumpTexGenLocked(tex);
                EraseDxt5MirrorLocked(tex);
                TextureMeta* m = GetMetaMutableLocked(tex);
                m->last_fmt = format;
                m->upload_kind = 4;
                m->generation = gen;
            }
        }
    }

    void OnFramebufferTexture2D(GLuint tex) {
        if (tex == 0) return;
        std::lock_guard<std::mutex> lk(mutex);
        const uint32_t gen = BumpTexGenLocked(tex);
        EraseDxt5MirrorLocked(tex);
        TextureMeta* m = GetMetaMutableLocked(tex);
        m->is_fbo_target = true;
        m->upload_kind = 6;
        m->generation = gen;
    }

    void OnDeleteTexture(GLuint tex) {
        if (tex == 0) return;
        std::lock_guard<std::mutex> lk(mutex);
        BumpTexGenLocked(tex);
        EraseDxt5MirrorLocked(tex);
        if (tex < kAtlasFastTexSlots) {
            meta_fast[tex] = TextureMeta{};
        } else {
            meta_overflow.erase(tex);
        }
    }

    std::shared_ptr<const Dxt5CpuMirror> SnapshotEligibleMirror(
        GLuint tex, const char** out_reject_reason = nullptr,
        TextureMeta* out_meta = nullptr, uint32_t* out_mir_mips = nullptr,
        size_t* out_mir_count = nullptr, size_t* out_mir_bytes = nullptr) {
        std::lock_guard<std::mutex> lk(mutex);
        auto fill_diag = [&](const char* reason, uint32_t mir_mips) {
            if (out_reject_reason) *out_reject_reason = reason;
            if (out_meta) {
                *out_meta = (tex < kAtlasFastTexSlots)
                                ? meta_fast[tex]
                                : (meta_overflow.count(tex) ? meta_overflow[tex] : TextureMeta{});
            }
            if (out_mir_mips) *out_mir_mips = mir_mips;
            if (out_mir_count) *out_mir_count = dxt5_mirrors.size();
            if (out_mir_bytes) *out_mir_bytes = dxt5_mirror_bytes;
        };
        auto it = dxt5_mirrors.find(tex);
        if (it == dxt5_mirrors.end()) {
            fill_diag("no_mirror", 0u);
            return nullptr;
        }
        Dxt5CpuMirror& m = *it->second;
        const uint32_t cur_gen = (tex < kAtlasFastTexSlots)
                                     ? gen_fast[tex].load(std::memory_order_relaxed)
                                     : (gen_overflow.count(tex) ? gen_overflow[tex] : 0u);
        if (!m.eligible) {
            fill_diag("mip_incomplete", m.mip_mask);
            return nullptr;
        }
        if (m.generation != cur_gen) {
            fill_diag("gen_mismatch", m.mip_mask);
            return nullptr;
        }
        m.last_seq = ++dxt5_mirror_seq;
        return it->second;
    }
};

// -----------------------------------------------------------------------------
// V4 Route A: Multi-page / 2D-Array 8K DXT5 Compressed Dynamic Atlas
// -----------------------------------------------------------------------------

struct Dxt5AtlasEntry {
    GLuint src_tex = 0;
    int page = -1;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int node_idx = -1;
    AtlasUvRemap uv;
    uint32_t generation = 0;
    uint64_t last_used_frame = 0;
    uint32_t est_draws = 1;
};

struct Dxt5HotStat {
    uint64_t last_frame = 0;
    uint32_t streak = 0;
};

struct Dxt5AtlasPage {
    GLuint gl_tex = 0;
    QuadtreeRectAllocator alloc;
};

struct Dxt5DynamicAtlas {
    bool init_attempted = false;
    bool ready = false;
    bool disabled = false;
    bool mipmapped = true;
    bool use_array_tex = false;
    GLuint array_tex = 0;
    int array_tex_unit = -1;
    int atlas_size = 8192;
    int num_pages = kDxt5DefaultPages;
    Dxt5AtlasPage pages[kDxt5MaxPages];

    std::unordered_map<GLuint, Dxt5AtlasEntry> residents;
    std::vector<Dxt5AtlasEntry*> resident_fast;
    std::vector<uint32_t> cand_draws_fast;
    std::vector<GLuint> cand_list;
    std::unordered_map<GLuint, uint64_t> cand_overflow;
    std::unordered_map<GLuint, Dxt5HotStat> hot_map;
    std::unordered_map<GLuint, uint8_t> diag_logged_skips;

    uint64_t total_uploads = 0;
    uint64_t total_evictions = 0;

    Dxt5DynamicAtlas()
        : resident_fast(kAtlasFastTexSlots, nullptr),
          cand_draws_fast(kAtlasFastTexSlots, 0) {}

    bool IsAtlasTex(GLuint t) const {
        if (!ready || t == 0) return false;
        if (use_array_tex) return (t == array_tex);
        for (int p = 0; p < num_pages; ++p) {
            if (pages[p].gl_tex == t) return true;
        }
        return false;
    }

    inline Dxt5AtlasEntry* FindResident(GLuint t) {
        if (!ready || t == 0) return nullptr;
        if (t < kAtlasFastTexSlots) return resident_fast[t];
        auto it = residents.find(t);
        return (it != residents.end()) ? &it->second : nullptr;
    }

    void InvalidateTexture(GLuint t) {
        if (t == 0) return;
        auto it = residents.find(t);
        if (it == residents.end()) return;
        const int p = it->second.page;
        if (p >= 0 && p < num_pages) {
            pages[p].alloc.Free(it->second.node_idx);
        }
        if (t < kAtlasFastTexSlots) resident_fast[t] = nullptr;
        residents.erase(it);
    }

    inline void NoteCandidate(GLuint t) {
        if (!ready || t == 0 || IsAtlasTex(t)) return;
        if (t < kAtlasFastTexSlots) {
            uint32_t& c = cand_draws_fast[t];
            if (c == 0) cand_list.push_back(t);
            c++;
        } else {
            cand_overflow[t]++;
        }
    }

    void ClearCandidates() {
        for (GLuint t : cand_list) {
            cand_draws_fast[t] = 0;
        }
        cand_list.clear();
        if (!cand_overflow.empty()) cand_overflow.clear();
    }

    void ResetWithoutGL() {
        for (int p = 0; p < kDxt5MaxPages; ++p) {
            pages[p].gl_tex = 0;
            pages[p].alloc.Reset(0);
        }
        use_array_tex = false;
        array_tex = 0;
        array_tex_unit = -1;
        residents.clear();
        std::fill(resident_fast.begin(), resident_fast.end(), nullptr);
        ClearCandidates();
        hot_map.clear();
        diag_logged_skips.clear();
        init_attempted = false;
        ready = false;
        disabled = false;
        total_uploads = 0;
        total_evictions = 0;
    }

    void DestroyGL(GLuint* batch_unit_tex, int batch_unit_count,
                   int active_tex_unit = 0, GLuint fallback_dummy_array_tex = 0) {
        if (array_tex != 0) {
            if (array_tex_unit >= 0 && real_glActiveTexture && real_glBindTexture) {
                real_glActiveTexture(GL_TEXTURE0 + array_tex_unit);
                real_glBindTexture(GL_TEXTURE_2D_ARRAY, fallback_dummy_array_tex);
                real_glActiveTexture(GL_TEXTURE0 + active_tex_unit);
            }
            if (real_glDeleteTextures) {
                real_glDeleteTextures(1, &array_tex);
            }
            array_tex = 0;
        }
        use_array_tex = false;
        array_tex_unit = -1;

        for (int p = 0; p < kDxt5MaxPages; ++p) {
            const GLuint t = pages[p].gl_tex;
            if (t != 0) {
                if (batch_unit_tex) {
                    for (int s = 0; s < batch_unit_count; ++s) {
                        if (batch_unit_tex[s] == t) batch_unit_tex[s] = 0;
                    }
                }
                if (real_glDeleteTextures) {
                    real_glDeleteTextures(1, &t);
                }
                pages[p].gl_tex = 0;
            }
            pages[p].alloc.Reset(0);
        }
        residents.clear();
        std::fill(resident_fast.begin(), resident_fast.end(), nullptr);
        ClearCandidates();
        hot_map.clear();
        diag_logged_skips.clear();
        init_attempted = false;
        ready = false;
        disabled = false;
    }

    bool EnsureInit(int active_tex_unit, const GLuint* bound_tex_2d,
                    bool allow_array_tex = false, int dedicated_array_unit = -1,
                    GLuint fallback_dummy_array_tex = 0) {
        if (init_attempted) return ready;
        init_attempted = true;

        int req_size = ParseAtlasEnvInt("DST_DXT5_ATLAS_SIZE", 8192);
        int req_pages = ParseAtlasEnvInt("DST_DXT5_ATLAS_PAGES", kDxt5DefaultPages);
        if (req_size <= 0 || req_pages <= 0) {
            disabled = true;
            LogMsg("[DSTBatch] V4 DXT5 Atlas disabled by env (size=%d, pages=%d); using V3 fallback",
                   req_size, req_pages);
            return false;
        }
        if (req_size != 4096 && req_size != 8192) {
            req_size = 8192;
        }
        req_pages = std::max(1, std::min(kDxt5MaxPages, req_pages));

        if (!real_glCompressedTexImage2D || !real_glCompressedTexSubImage2D ||
            !real_glGenTextures || !real_glBindTexture || !real_glTexParameteri ||
            !real_glDeleteTextures || !real_glGetError) {
            disabled = true;
            LogMsg("[DSTBatch] V4 DXT5 Atlas unavailable (missing GL symbols); using V3 fallback");
            return false;
        }

        GLint max_tex_sz = 8192;
        if (real_glGetIntegerv) {
            real_glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex_sz);
        }
        if (max_tex_sz >= 4096 && req_size > max_tex_sz) {
            req_size = 4096;
        }
        if (req_size > max_tex_sz) {
            disabled = true;
            LogMsg("[DSTBatch] V4 DXT5 Atlas unavailable (GL_MAX_TEXTURE_SIZE=%d < 4096)", max_tex_sz);
            return false;
        }

        const char* ver = real_glGetString ? reinterpret_cast<const char*>(real_glGetString(GL_VERSION)) : nullptr;
        const bool is_es2 = IsGlEs2Version(ver);
        mipmapped = !is_es2;
        const int mip_count = mipmapped ? kDxt5MipLevels : 1;

        // First attempt ES 3.0+ GL_TEXTURE_2D_ARRAY (all pages share 1 dedicated texture unit!)
        if (allow_array_tex && dedicated_array_unit >= 6 &&
            real_glCompressedTexImage3D && real_glCompressedTexSubImage3D && real_glActiveTexture) {
            GLint max_arr_layers = 256;
            if (real_glGetIntegerv) {
                real_glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &max_arr_layers);
            }
            const int cap_pages = std::min(req_pages, std::max(1, static_cast<int>(max_arr_layers)));
            const int page_tries[2] = { cap_pages, (cap_pages > 4) ? 4 : 0 };

            real_glActiveTexture(GL_TEXTURE0 + dedicated_array_unit);
            for (int try_layers : page_tries) {
                if (try_layers <= 0) continue;
                DrainGlErrors();
                GLuint tex = 0;
                real_glGenTextures(1, &tex);
                real_glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
                if (mipmapped) {
                    real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_BASE_LEVEL, 0);
                    real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, mip_count - 1);
                    real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                } else {
                    real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                }
                real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                real_glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

                bool alloc_ok = (real_glGetError() == GL_NO_ERROR);
                size_t total_vram = 0;
                for (int L = 0; L < mip_count && alloc_ok; ++L) {
                    const int msz = std::max(1, req_size >> L);
                    const size_t slice_bytes = Dxt5MipBytes(msz, msz);
                    const size_t level_bytes = slice_bytes * static_cast<size_t>(try_layers);
                    real_glCompressedTexImage3D(
                        GL_TEXTURE_2D_ARRAY, L, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,
                        msz, msz, try_layers, 0, static_cast<GLsizei>(level_bytes), nullptr);
                    if (real_glGetError() != GL_NO_ERROR) {
                        alloc_ok = false;
                    } else {
                        total_vram += level_bytes;
                    }
                }

                if (alloc_ok) {
                    use_array_tex = true;
                    array_tex = tex;
                    array_tex_unit = dedicated_array_unit;
                    atlas_size = req_size;
                    num_pages = try_layers;
                    for (int p = 0; p < num_pages; ++p) {
                        pages[p].gl_tex = tex;
                        pages[p].alloc.Reset(req_size);
                    }
                    real_glActiveTexture(GL_TEXTURE0 + active_tex_unit);
                    ready = true;
                    LogMsg("[DSTBatch] V4 DXT5 Array Atlas ready: %dx%d x %d layers on unit %d (%d mips, %.1f MB VRAM)",
                           atlas_size, atlas_size, num_pages, array_tex_unit, mip_count,
                           static_cast<double>(total_vram) / (1024.0 * 1024.0));
                    return true;
                }

                real_glBindTexture(GL_TEXTURE_2D_ARRAY, fallback_dummy_array_tex);
                real_glDeleteTextures(1, &tex);
            }
            real_glBindTexture(GL_TEXTURE_2D_ARRAY, fallback_dummy_array_tex);
            real_glActiveTexture(GL_TEXTURE0 + active_tex_unit);
        }

        // Fallback: multi-page standalone GL_TEXTURE_2D textures
        std::vector<uint8_t> zeros;
        bool need_nonnull_init = is_es2;

        if (active_tex_unit != 0 && real_glActiveTexture) {
            real_glActiveTexture(GL_TEXTURE0);
        }
        const GLuint prev_tex0 = bound_tex_2d[0];

        int ok_pages = 0;
        size_t per_page_vram = 0;
        for (int p = 0; p < req_pages; ++p) {
            DrainGlErrors();
            GLuint tex = 0;
            real_glGenTextures(1, &tex);
            real_glBindTexture(GL_TEXTURE_2D, tex);
            if (mipmapped) {
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mip_count - 1);
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            } else {
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            }
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

            bool alloc_ok = (real_glGetError() == GL_NO_ERROR);
            size_t page_bytes = 0;
            for (int L = 0; L < mip_count && alloc_ok; ++L) {
                const int msz = std::max(1, req_size >> L);
                const size_t mbytes = Dxt5MipBytes(msz, msz);
                if (!need_nonnull_init) {
                    real_glCompressedTexImage2D(GL_TEXTURE_2D, L, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,
                                                msz, msz, 0, static_cast<GLsizei>(mbytes), nullptr);
                    if (real_glGetError() != GL_NO_ERROR) {
                        DrainGlErrors();
                        need_nonnull_init = true;
                    }
                }
                if (need_nonnull_init) {
                    if (zeros.size() < mbytes) zeros.assign(Dxt5MipBytes(req_size, req_size), 0);
                    real_glCompressedTexImage2D(GL_TEXTURE_2D, L, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,
                                                msz, msz, 0, static_cast<GLsizei>(mbytes), zeros.data());
                    if (real_glGetError() != GL_NO_ERROR) {
                        alloc_ok = false;
                    }
                }
                if (alloc_ok) {
                    page_bytes += mbytes;
                }
            }

            if (alloc_ok) {
                pages[ok_pages].gl_tex = tex;
                pages[ok_pages].alloc.Reset(req_size);
                per_page_vram = page_bytes;
                ok_pages++;
            } else {
                real_glBindTexture(GL_TEXTURE_2D, prev_tex0);
                real_glDeleteTextures(1, &tex);
                LogMsg("[DSTBatch] V4 DXT5 Atlas page %d (%dx%d) allocation failed", p, req_size, req_size);
                break;
            }
        }

        real_glBindTexture(GL_TEXTURE_2D, prev_tex0);
        if (active_tex_unit != 0 && real_glActiveTexture) {
            real_glActiveTexture(GL_TEXTURE0 + active_tex_unit);
        }

        if (ok_pages == 0) {
            disabled = true;
            LogMsg("[DSTBatch] V4 DXT5 Atlas init failed; staying on V3 multi-texture");
            return false;
        }

        atlas_size = req_size;
        num_pages = ok_pages;
        ready = true;
        LogMsg("[DSTBatch] V4 DXT5 Atlas ready: %dx%d x %d pages (%d mips, %.1f MB VRAM)",
               atlas_size, atlas_size, num_pages, mip_count,
               (static_cast<double>(per_page_vram) * num_pages) / (1024.0 * 1024.0));
        return true;
    }

    std::vector<uint8_t> upload_scratch;

    void UploadToPage(int page, const Dxt5AtlasEntry& e, const Dxt5CpuMirror& mirror,
                      int active_tex_unit, const GLuint* bound_tex_2d) {
        if (!ready || page < 0 || page >= num_pages) return;

        const int mip_count = mipmapped ? kDxt5MipLevels : 1;
        if (use_array_tex && array_tex != 0 && real_glCompressedTexSubImage3D && real_glActiveTexture) {
            if (active_tex_unit != array_tex_unit) {
                real_glActiveTexture(GL_TEXTURE0 + array_tex_unit);
            }
            for (int L = 0; L < mip_count; ++L) {
                const int mx = e.x >> L;
                const int my = e.y >> L;
                const int mw = std::max(1, e.w >> L);
                const int mh = std::max(1, e.h >> L);
                const auto& mip_data = mirror.mips[L];
                const uint8_t* upload_ptr = mip_data.data();
                size_t upload_size = mip_data.size();
                if (mirror.mip_rle[L]) {
                    if (!Dxt5RleDecompress(mip_data.data(), mip_data.size(),
                                           mirror.mip_raw_bytes[L], upload_scratch)) {
                        continue;
                    }
                    upload_ptr = upload_scratch.data();
                    upload_size = upload_scratch.size();
                }
                real_glCompressedTexSubImage3D(
                    GL_TEXTURE_2D_ARRAY, L, mx, my, page, mw, mh, 1,
                    GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,
                    static_cast<GLsizei>(upload_size),
                    upload_ptr);
            }
            if (active_tex_unit != array_tex_unit) {
                real_glActiveTexture(GL_TEXTURE0 + active_tex_unit);
            }
            return;
        }

        if (pages[page].gl_tex == 0) return;
        if (active_tex_unit != 0 && real_glActiveTexture) {
            real_glActiveTexture(GL_TEXTURE0);
        }
        real_glBindTexture(GL_TEXTURE_2D, pages[page].gl_tex);

        for (int L = 0; L < mip_count; ++L) {
            const int mx = e.x >> L;
            const int my = e.y >> L;
            const int mw = std::max(1, e.w >> L);
            const int mh = std::max(1, e.h >> L);
            const auto& mip_data = mirror.mips[L];
            const uint8_t* upload_ptr = mip_data.data();
            size_t upload_size = mip_data.size();
            if (mirror.mip_rle[L]) {
                if (!Dxt5RleDecompress(mip_data.data(), mip_data.size(),
                                       mirror.mip_raw_bytes[L], upload_scratch)) {
                    continue;
                }
                upload_ptr = upload_scratch.data();
                upload_size = upload_scratch.size();
            }
            real_glCompressedTexSubImage2D(GL_TEXTURE_2D, L, mx, my, mw, mh,
                                           GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,
                                           static_cast<GLsizei>(upload_size),
                                           upload_ptr);
        }

        real_glBindTexture(GL_TEXTURE_2D, bound_tex_2d[0]);
        if (active_tex_unit != 0 && real_glActiveTexture) {
            real_glActiveTexture(GL_TEXTURE0 + active_tex_unit);
        }
    }

    bool EvictOldest(uint64_t cur_frame, uint64_t cand_draws) {
        GLuint best_tex = 0;
        uint64_t oldest_used = UINT64_MAX;
        uint32_t best_est_draws = UINT32_MAX;
        uint64_t oldest_grace_used = UINT64_MAX;
        GLuint best_grace_tex = 0;

        for (const auto& kv : residents) {
            const Dxt5AtlasEntry& e = kv.second;
            if (e.last_used_frame + kDxt5HotProtectFrames >= cur_frame) continue;
            if (cur_frame - e.last_used_frame >= kDxt5EvictGraceFrames) {
                if (e.last_used_frame < oldest_grace_used) {
                    oldest_grace_used = e.last_used_frame;
                    best_grace_tex = kv.first;
                }
            } else if (cand_draws > static_cast<uint64_t>(e.est_draws) * 2ull) {
                if (e.est_draws < best_est_draws ||
                    (e.est_draws == best_est_draws && e.last_used_frame < oldest_used)) {
                    best_est_draws = e.est_draws;
                    oldest_used = e.last_used_frame;
                    best_tex = kv.first;
                }
            }
        }
        const GLuint victim = (best_grace_tex != 0) ? best_grace_tex : best_tex;
        if (victim == 0) return false;
        InvalidateTexture(victim);
        total_evictions++;
        return true;
    }

    bool TryAllocateAnyPage(int req_w, int req_h, int& out_page, QuadtreeRectAllocator::Rect& out_rect) {
        int best_page = -1;
        uint64_t most_free = 0;
        QuadtreeRectAllocator::Rect best_rect;
        for (int p = 0; p < num_pages; ++p) {
            QuadtreeRectAllocator::Rect r;
            if (pages[p].alloc.Allocate(req_w, req_h, r)) {
                const uint64_t fa = pages[p].alloc.FreeArea();
                if (best_page < 0 || fa > most_free) {
                    if (best_page >= 0) {
                        pages[best_page].alloc.Free(best_rect.node_idx);
                    }
                    best_page = p;
                    best_rect = r;
                    most_free = fa;
                } else {
                    pages[p].alloc.Free(r.node_idx);
                }
            }
        }
        if (best_page < 0) return false;
        out_page = best_page;
        out_rect = best_rect;
        return true;
    }

    void EndOfFrameMaintain(uint64_t cur_frame, SharedTexTracking& tracking,
                            int active_tex_unit, const GLuint* bound_tex_2d) {
        if (!ready) return;
        if (!cand_list.empty() || !cand_overflow.empty()) {
            struct Cand { GLuint tex; uint64_t draws; };
            std::vector<Cand> ready_list;
            ready_list.reserve(cand_list.size() + cand_overflow.size());

            auto process_cand = [&](GLuint tex, uint64_t draws) {
                if (FindResident(tex) != nullptr) return;
                Dxt5HotStat& hs = hot_map[tex];
                if (hs.last_frame + 1 == cur_frame) {
                    hs.streak++;
                } else {
                    hs.streak = 1;
                }
                hs.last_frame = cur_frame;
                if (draws >= kDxt5HotDrawThreshold || hs.streak >= kDxt5HotStreakThreshold) {
                    ready_list.push_back(Cand{tex, draws});
                }
            };

            for (GLuint tex : cand_list) {
                const uint64_t draws = cand_draws_fast[tex];
                cand_draws_fast[tex] = 0;
                process_cand(tex, draws);
            }
            cand_list.clear();
            if (!cand_overflow.empty()) {
                for (const auto& kv : cand_overflow) {
                    process_cand(kv.first, kv.second);
                }
                cand_overflow.clear();
            }

            std::sort(ready_list.begin(), ready_list.end(),
                      [](const Cand& a, const Cand& b) { return a.draws > b.draws; });

            int uploads_this_frame = 0;
            size_t uploaded_bytes_this_frame = 0;
            bool no_evictable = false;
            for (const Cand& c : ready_list) {
                if (uploads_this_frame >= kDxt5MaxUploadsPerFrame) break;
                if (uploads_this_frame > 0 && uploaded_bytes_this_frame >= kDxt5MaxUploadBytesPerFrame) break;

                const GLuint tex = c.tex;
                const char* rej_reason = nullptr;
                TextureMeta rej_meta{};
                uint32_t mir_mips = 0;
                size_t mir_cnt = 0, mir_bytes = 0;
                auto mirror = tracking.SnapshotEligibleMirror(
                    tex, &rej_reason, &rej_meta, &mir_mips, &mir_cnt, &mir_bytes);
                if (!mirror) {
                    if (c.draws >= 16 && diag_logged_skips.size() < 16 && diag_logged_skips.find(tex) == diag_logged_skips.end()) {
                        diag_logged_skips[tex] = 1;
                        LogMsg("[DSTBatch] DXT5 skip tex=%u draws=%llu reason=%s (w=%d h=%d fmt=0x%x seen_mips=0x%x mir_mips=0x%x kind=%u ev=%u mir=%zu/%.1fMB)",
                               tex, static_cast<unsigned long long>(c.draws),
                               rej_reason ? rej_reason : "unknown",
                               rej_meta.width, rej_meta.height, rej_meta.last_fmt,
                               rej_meta.seen_mip_mask, mir_mips,
                               static_cast<unsigned>(rej_meta.upload_kind),
                               static_cast<unsigned>(rej_meta.mir_evicted),
                               mir_cnt, static_cast<double>(mir_bytes) / (1024.0 * 1024.0));
                    }
                    continue;
                }
                if (!IsEligibleDxt5Dim(mirror->base_w, mirror->base_h, atlas_size)) continue;

                const size_t est_upload_bytes = (mirror->raw_total_bytes > 0)
                                                    ? mirror->raw_total_bytes
                                                    : Dxt5MipBytes(mirror->base_w, mirror->base_h);
                if (uploads_this_frame > 0 &&
                    uploaded_bytes_this_frame + est_upload_bytes > kDxt5MaxUploadBytesPerFrame) {
                    continue;
                }

                Dxt5AtlasEntry* cur = FindResident(tex);
                if (cur != nullptr && cur->generation == mirror->generation) continue;
                if (cur != nullptr) InvalidateTexture(tex);

                if (no_evictable) {
                    const uint64_t req_area = static_cast<uint64_t>(mirror->base_w) * static_cast<uint64_t>(mirror->base_h);
                    bool any_room = false;
                    for (int p = 0; p < num_pages; ++p) {
                        if (pages[p].alloc.FreeArea() >= req_area) {
                            any_room = true;
                            break;
                        }
                    }
                    if (!any_room) continue;
                }

                int chosen_page = -1;
                QuadtreeRectAllocator::Rect rect;
                bool placed = TryAllocateAnyPage(mirror->base_w, mirror->base_h, chosen_page, rect);
                for (int ev = 0; !placed && !no_evictable && ev < 16; ++ev) {
                    if (!EvictOldest(cur_frame, c.draws)) {
                        no_evictable = true;
                        break;
                    }
                    placed = TryAllocateAnyPage(mirror->base_w, mirror->base_h, chosen_page, rect);
                }
                if (!placed) continue;

                Dxt5AtlasEntry e;
                e.src_tex = tex;
                e.page = chosen_page;
                e.x = rect.x;
                e.y = rect.y;
                e.w = rect.w;
                e.h = rect.h;
                e.node_idx = rect.node_idx;
                e.uv.u0 = static_cast<float>(rect.x) / static_cast<float>(atlas_size);
                e.uv.v0 = static_cast<float>(rect.y) / static_cast<float>(atlas_size);
                e.uv.du = static_cast<float>(rect.w) / static_cast<float>(atlas_size);
                e.uv.dv = static_cast<float>(rect.h) / static_cast<float>(atlas_size);
                const float hu = (rect.w > 0) ? (0.5f / static_cast<float>(rect.w)) : 0.0f;
                const float hv = (rect.h > 0) ? (0.5f / static_cast<float>(rect.h)) : 0.0f;
                e.uv.min_u = (hu < 0.5f) ? hu : 0.0f;
                e.uv.max_u = 1.0f - e.uv.min_u;
                e.uv.min_v = (hv < 0.5f) ? hv : 0.0f;
                e.uv.max_v = 1.0f - e.uv.min_v;
                e.generation = mirror->generation;
                e.last_used_frame = cur_frame;
                e.est_draws = static_cast<uint32_t>(std::min<uint64_t>(c.draws, UINT32_MAX));

                UploadToPage(chosen_page, e, *mirror, active_tex_unit, bound_tex_2d);

                Dxt5AtlasEntry& stored = residents[tex];
                stored = e;
                if (tex < kAtlasFastTexSlots) resident_fast[tex] = &stored;
                total_uploads++;
                uploads_this_frame++;
                uploaded_bytes_this_frame += est_upload_bytes;
            }
        }

        if (cur_frame % 60 == 0 && !hot_map.empty()) {
            for (auto it = hot_map.begin(); it != hot_map.end();) {
                if (cur_frame > it->second.last_frame && (cur_frame - it->second.last_frame) > 300) {
                    it = hot_map.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
};

// -----------------------------------------------------------------------------
// V4 Route B: GPU FBO RT Dynamic Atlas (Quadtree 64px Leaf + ES3 Sampler Blit)
// -----------------------------------------------------------------------------

struct RtSavedGLState {
    bool fbo_known = false;
    GLuint bound_fbo = 0;
    bool vp_known = false;
    GLint viewport[4] = {0, 0, 0, 0};
    bool sc_known = false;
    GLint scissor[4] = {0, 0, 0, 0};
    bool has_color_mask = false;
    GLboolean cm[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    bool has_depth_mask = false;
    GLboolean depth_mask = GL_TRUE;
    int8_t blend = -1;
    int8_t depth_test = -1;
    int8_t cull_face = -1;
    int8_t scissor_test = -1;
    int8_t stencil_test = -1;
};

struct RtAtlasEntry {
    GLuint src_tex = 0;
    int rx = 0, ry = 0, rw = 0, rh = 0;
    int node_idx = -1;
    int pw = 0, ph = 0;
    AtlasUvRemap uv;
    uint32_t generation = 0;
    uint64_t last_used_frame = 0;
    uint32_t est_draws = 1;
    bool active = false;
};

struct RtHotCandidate {
    uint64_t last_frame = 0;
    uint32_t seen_frames = 0;
    uint32_t draws_in_frame = 0;
};

struct DynamicRTAtlas {
    bool init_attempted = false;
    bool ready = false;
    bool disabled = false;
    bool mipmapped = true;
    bool use_es3_sampler_blit = false;

    int atlas_size = 16384;
    int grid_dim = 64;
    QuadtreeRectAllocator alloc;

    GLuint rt_tex = 0;
    GLuint atlas_fbo = 0;
    GLuint blit_prog = 0;
    GLuint blit_vbo = 0;
    GLuint blit_vao = 0;
    GLuint blit_sampler_nomip = 0;
    GLuint blit_sampler_mip = 0;
    PFN_glBindVertexArray blit_bind_vao_fn = nullptr;
    GLint u_blit_src = -1;
    GLint u_blit_lod = -1;

    std::unordered_map<GLuint, RtAtlasEntry> residents;
    std::vector<RtAtlasEntry*> resident_fast;
    std::vector<RtHotCandidate> hot_fast;
    std::unordered_map<GLuint, RtHotCandidate> hot_overflow;
    std::vector<GLuint> frame_candidates;

    uint64_t total_blits = 0;
    uint64_t total_evicts = 0;

    DynamicRTAtlas()
        : resident_fast(kAtlasFastTexSlots, nullptr),
          hot_fast(kAtlasFastTexSlots) {}

    int TilesUsedEquiv() const {
        return static_cast<int>((alloc.UsedArea() + 65535ull) / 65536ull);
    }

    int TotalTilesEquiv() const {
        return grid_dim * grid_dim;
    }

    inline RtAtlasEntry* FindResident(GLuint tex) {
        if (tex == 0 || !ready) return nullptr;
        if (tex < kAtlasFastTexSlots) return resident_fast[tex];
        auto it = residents.find(tex);
        return (it != residents.end()) ? &it->second : nullptr;
    }

    inline void NoteCandidate(GLuint tex, uint64_t cur_frame) {
        if (tex == 0 || disabled || tex == rt_tex) return;
        RtHotCandidate& hc = (tex < kAtlasFastTexSlots) ? hot_fast[tex] : hot_overflow[tex];
        if (hc.last_frame != cur_frame) {
            if (cur_frame > hc.last_frame + 120) {
                hc.seen_frames = 0;
            }
            hc.last_frame = cur_frame;
            hc.seen_frames++;
            hc.draws_in_frame = 1;
            frame_candidates.push_back(tex);
        } else {
            hc.draws_in_frame++;
        }
    }

    void InvalidateTexture(GLuint tex) {
        if (tex == 0 || tex == rt_tex) return;
        auto it = residents.find(tex);
        if (it == residents.end()) return;
        if (it->second.active && it->second.node_idx >= 0) {
            alloc.Free(it->second.node_idx);
        }
        if (tex < kAtlasFastTexSlots) resident_fast[tex] = nullptr;
        residents.erase(it);
    }

    bool EvictOldest(uint64_t cur_frame, uint32_t cand_draws) {
        GLuint victim_grace = 0;
        uint64_t oldest_grace = UINT64_MAX;
        GLuint victim_cold = 0;
        uint32_t coldest_draws = UINT32_MAX;
        uint64_t oldest_cold = UINT64_MAX;

        for (const auto& kv : residents) {
            const RtAtlasEntry& e = kv.second;
            if (!e.active) continue;
            const uint64_t last = e.last_used_frame;
            if (last + kRtHotProtectFrames >= cur_frame) continue;
            const uint64_t age = cur_frame - last;
            if (age >= kRtEvictGraceFrames) {
                if (last < oldest_grace) {
                    oldest_grace = last;
                    victim_grace = kv.first;
                }
            } else if (static_cast<uint64_t>(cand_draws) > static_cast<uint64_t>(e.est_draws) * 2ull) {
                if (e.est_draws < coldest_draws ||
                    (e.est_draws == coldest_draws && last < oldest_cold)) {
                    coldest_draws = e.est_draws;
                    oldest_cold = last;
                    victim_cold = kv.first;
                }
            }
        }
        const GLuint victim = (victim_grace != 0) ? victim_grace : victim_cold;
        if (victim == 0) return false;
        InvalidateTexture(victim);
        total_evicts++;
        return true;
    }

    void ResetWithoutGL() {
        alloc.Reset(0);
        rt_tex = 0;
        atlas_fbo = 0;
        blit_prog = 0;
        blit_vbo = 0;
        blit_vao = 0;
        blit_sampler_nomip = 0;
        blit_sampler_mip = 0;
        blit_bind_vao_fn = nullptr;
        u_blit_src = -1;
        u_blit_lod = -1;
        use_es3_sampler_blit = false;
        residents.clear();
        std::fill(resident_fast.begin(), resident_fast.end(), nullptr);
        std::fill(hot_fast.begin(), hot_fast.end(), RtHotCandidate{});
        hot_overflow.clear();
        frame_candidates.clear();
        init_attempted = false;
        ready = false;
        disabled = false;
        total_blits = 0;
        total_evicts = 0;
    }

    void DestroyGL(GLuint* batch_unit_tex, int batch_unit_count) {
        if (rt_tex != 0) {
            if (batch_unit_tex) {
                for (int s = 0; s < batch_unit_count; ++s) {
                    if (batch_unit_tex[s] == rt_tex) batch_unit_tex[s] = 0;
                }
            }
            if (real_glDeleteTextures) real_glDeleteTextures(1, &rt_tex);
            rt_tex = 0;
        }
        if (blit_sampler_nomip != 0) {
            if (real_glDeleteSamplers) real_glDeleteSamplers(1, &blit_sampler_nomip);
            blit_sampler_nomip = 0;
        }
        if (blit_sampler_mip != 0) {
            if (real_glDeleteSamplers) real_glDeleteSamplers(1, &blit_sampler_mip);
            blit_sampler_mip = 0;
        }
        if (atlas_fbo != 0) {
            if (real_glDeleteFramebuffers) real_glDeleteFramebuffers(1, &atlas_fbo);
            atlas_fbo = 0;
        }
        if (blit_vao != 0) {
            if (real_glDeleteVertexArrays) real_glDeleteVertexArrays(1, &blit_vao);
            blit_vao = 0;
        }
        blit_bind_vao_fn = nullptr;
        if (blit_vbo != 0) {
            if (real_glDeleteBuffers) real_glDeleteBuffers(1, &blit_vbo);
            blit_vbo = 0;
        }
        if (blit_prog != 0) {
            if (real_glDeleteProgram) real_glDeleteProgram(blit_prog);
            blit_prog = 0;
        }
        u_blit_src = -1;
        u_blit_lod = -1;
        use_es3_sampler_blit = false;
        alloc.Reset(0);
        residents.clear();
        std::fill(resident_fast.begin(), resident_fast.end(), nullptr);
        std::fill(hot_fast.begin(), hot_fast.end(), RtHotCandidate{});
        hot_overflow.clear();
        frame_candidates.clear();
        init_attempted = false;
        ready = false;
        disabled = false;
    }

    static GLuint TryCompileBlitProg(const char* vs_src, const char* fs_src) {
        GLuint vs = real_glCreateShader(GL_VERTEX_SHADER);
        GLuint fs = real_glCreateShader(GL_FRAGMENT_SHADER);
        real_glShaderSource(vs, 1, &vs_src, nullptr);
        real_glShaderSource(fs, 1, &fs_src, nullptr);
        real_glCompileShader(vs);
        real_glCompileShader(fs);
        GLint ok_vs = 0, ok_fs = 0;
        real_glGetShaderiv(vs, GL_COMPILE_STATUS, &ok_vs);
        real_glGetShaderiv(fs, GL_COMPILE_STATUS, &ok_fs);
        if (!ok_vs || !ok_fs) {
            real_glDeleteShader(vs);
            real_glDeleteShader(fs);
            return 0;
        }
        GLuint prog = real_glCreateProgram();
        real_glAttachShader(prog, vs);
        real_glAttachShader(prog, fs);
        real_glBindAttribLocation(prog, 0, "a_pos");
        real_glBindAttribLocation(prog, 1, "a_uv");
        real_glLinkProgram(prog);
        real_glDeleteShader(vs);
        real_glDeleteShader(fs);
        GLint ok_link = 0;
        real_glGetProgramiv(prog, GL_LINK_STATUS, &ok_link);
        if (!ok_link) {
            real_glDeleteProgram(prog);
            return 0;
        }
        return prog;
    }

    bool EnsureInitGL(int active_tex_unit, const GLuint* bound_tex_2d,
                      GLuint orig_vao, GLuint orig_vbo, const RtSavedGLState& saved_gl) {
        if (ready) return true;
        if (init_attempted || disabled) return false;
        init_attempted = true;

        int requested_size = ParseAtlasEnvInt("DST_RT_ATLAS_SIZE", 16384);
        if (requested_size == 0) {
            disabled = true;
            LogMsg("[DSTBatch] V4 RT Atlas disabled via DST_RT_ATLAS_SIZE=0");
            return false;
        }
        if (requested_size != 4096 && requested_size != 8192 && requested_size != 16384) {
            requested_size = 16384;
        }

        if (!real_glGenFramebuffers || !real_glDeleteFramebuffers ||
            !real_glFramebufferTexture2D || !real_glCheckFramebufferStatus ||
            !real_glBindFramebuffer || !real_glGenTextures || !real_glBindTexture ||
            !real_glDeleteTextures || !real_glTexParameteri || !real_glGetTexParameteriv ||
            !real_glGetError || !real_glGetFloatv || !real_glGetBooleanv ||
            !real_glIsEnabled || !real_glClearColor || !real_glActiveTexture) {
            disabled = true;
            LogMsg("[DSTBatch] V4 RT Atlas unavailable: missing FBO/GL entry points");
            return false;
        }

        const char* ver = real_glGetString ? reinterpret_cast<const char*>(real_glGetString(GL_VERSION)) : nullptr;
        const bool is_gl2 = (ver != nullptr && ver[0] == '2');
        const bool is_es2 = IsGlEs2Version(ver);
        const bool is_es3 = IsGlEs3OrNewer(ver);
        mipmapped = !is_es2;

        if (is_es3 && real_glGenSamplers && real_glDeleteSamplers &&
            real_glBindSampler && real_glSamplerParameteri && real_glUniform1f) {
            static const char* kBlitVS300 =
                "#version 300 es\n"
                "precision highp float;\n"
                "in vec2 a_pos;\n"
                "in vec2 a_uv;\n"
                "out vec2 v_uv;\n"
                "void main() {\n"
                "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                "    v_uv = a_uv;\n"
                "}\n";
            static const char* kBlitFS300 =
                "#version 300 es\n"
                "precision highp float;\n"
                "uniform sampler2D u_src;\n"
                "uniform float u_lod;\n"
                "in vec2 v_uv;\n"
                "out vec4 fragColor;\n"
                "void main() {\n"
                "    fragColor = textureLod(u_src, v_uv, u_lod);\n"
                "}\n";
            blit_prog = TryCompileBlitProg(kBlitVS300, kBlitFS300);
            if (blit_prog != 0) {
                real_glGenSamplers(1, &blit_sampler_nomip);
                real_glGenSamplers(1, &blit_sampler_mip);
                if (blit_sampler_nomip != 0 && blit_sampler_mip != 0) {
                    real_glSamplerParameteri(blit_sampler_nomip, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    real_glSamplerParameteri(blit_sampler_nomip, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    real_glSamplerParameteri(blit_sampler_nomip, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    real_glSamplerParameteri(blit_sampler_nomip, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

                    real_glSamplerParameteri(blit_sampler_mip, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
                    real_glSamplerParameteri(blit_sampler_mip, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    real_glSamplerParameteri(blit_sampler_mip, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    real_glSamplerParameteri(blit_sampler_mip, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    use_es3_sampler_blit = true;
                } else {
                    if (blit_sampler_nomip) real_glDeleteSamplers(1, &blit_sampler_nomip);
                    if (blit_sampler_mip) real_glDeleteSamplers(1, &blit_sampler_mip);
                    blit_sampler_nomip = 0;
                    blit_sampler_mip = 0;
                    real_glDeleteProgram(blit_prog);
                    blit_prog = 0;
                }
            }
        }

        if (blit_prog == 0) {
            static const char* kBlitVS =
                "attribute vec2 a_pos;\n"
                "attribute vec2 a_uv;\n"
                "varying vec2 v_uv;\n"
                "void main() {\n"
                "    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
                "    v_uv = a_uv;\n"
                "}\n";
            static const char* kBlitFS =
                "#ifdef GL_ES\n"
                "precision highp float;\n"
                "#endif\n"
                "uniform sampler2D u_src;\n"
                "varying vec2 v_uv;\n"
                "void main() {\n"
                "    gl_FragColor = texture2D(u_src, v_uv);\n"
                "}\n";
            blit_prog = TryCompileBlitProg(kBlitVS, kBlitFS);
        }

        if (blit_prog == 0) {
            disabled = true;
            LogMsg("[DSTBatch] V4 RT Atlas blit shader compile/link failed");
            return false;
        }
        u_blit_src = real_glGetUniformLocation(blit_prog, "u_src");
        u_blit_lod = use_es3_sampler_blit ? real_glGetUniformLocation(blit_prog, "u_lod") : -1;

        static const float kQuad[16] = {
            -1.0f, -1.0f, 0.0f, 0.0f,
             1.0f, -1.0f, 1.0f, 0.0f,
            -1.0f,  1.0f, 0.0f, 1.0f,
             1.0f,  1.0f, 1.0f, 1.0f,
        };
        GLint prev_fbo = 0;
        if (saved_gl.fbo_known) {
            prev_fbo = static_cast<GLint>(saved_gl.bound_fbo);
        } else {
            real_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
        }
        GLint prev_ab = static_cast<GLint>(orig_vbo);
        if (orig_vbo == 0) {
            real_glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_ab);
        }

        real_glGenBuffers(1, &blit_vbo);
        real_glBindBuffer(GL_ARRAY_BUFFER, blit_vbo);
        real_glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);

        if (!is_gl2 && real_glGenVertexArrays && real_glBindVertexArray) {
            real_glGenVertexArrays(1, &blit_vao);
            if (blit_vao != 0) {
                blit_bind_vao_fn = real_glBindVertexArray;
                blit_bind_vao_fn(blit_vao);
                real_glBindBuffer(GL_ARRAY_BUFFER, blit_vbo);
                real_glEnableVertexAttribArray(0);
                real_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void*>(0));
                real_glEnableVertexAttribArray(1);
                real_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void*>(8));
                blit_bind_vao_fn(orig_vao);
            }
        }
        real_glBindBuffer(GL_ARRAY_BUFFER, (orig_vbo != 0) ? orig_vbo : static_cast<GLuint>(prev_ab));

        real_glGenFramebuffers(1, &atlas_fbo);

        GLint max_tex_sz = 16384;
        real_glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_tex_sz);

        int candidates[3] = { requested_size, (requested_size > 8192) ? 8192 : 0, 4096 };
        const int prev_unit = (active_tex_unit >= 0 && active_tex_unit < 32) ? active_tex_unit : 0;
        const GLuint prev_tex = bound_tex_2d[prev_unit];
        const int mip_count = mipmapped ? kRtAtlasMipLevels : 1;
        const GLint internal_fmt = is_es2 ? GL_RGBA : GL_RGBA8;

        for (int cand : candidates) {
            if (cand <= 0 || cand > max_tex_sz) continue;
            DrainGlErrors();

            GLuint tex = 0;
            real_glGenTextures(1, &tex);
            real_glBindTexture(GL_TEXTURE_2D, tex);
            if (mipmapped) {
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mip_count - 1);
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            } else {
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            }
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

            bool alloc_ok = (real_glGetError() == GL_NO_ERROR);
            for (int L = 0; L < mip_count && alloc_ok; ++L) {
                const int msz = cand >> L;
                real_glTexImage2D(GL_TEXTURE_2D, L, internal_fmt, msz, msz, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                if (real_glGetError() != GL_NO_ERROR) {
                    alloc_ok = false;
                }
            }

            if (alloc_ok) {
                real_glBindFramebuffer(GL_FRAMEBUFFER, atlas_fbo);
                real_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
                GLenum status = real_glCheckFramebufferStatus(GL_FRAMEBUFFER);
                real_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
                real_glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));
                if (status == GL_FRAMEBUFFER_COMPLETE && real_glGetError() == GL_NO_ERROR) {
                    rt_tex = tex;
                    atlas_size = cand;
                    grid_dim = cand / kRtAtlasTileSize;
                    alloc.Reset(cand);
                    ready = true;
                    break;
                }
                LogMsg("[DSTBatch] V4 RT Atlas candidate %dx%d FBO incomplete (status=0x%x)", cand, cand, status);
            } else {
                LogMsg("[DSTBatch] V4 RT Atlas candidate %dx%d allocation failed", cand, cand);
            }
            real_glBindTexture(GL_TEXTURE_2D, prev_tex);
            real_glDeleteTextures(1, &tex);
        }

        real_glBindTexture(GL_TEXTURE_2D, prev_tex);
        real_glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));

        if (!ready) {
            DestroyGL(nullptr, 0);
            disabled = true;
            init_attempted = true;
            LogMsg("[DSTBatch] V4 RT Atlas init failed; staying on V3 multi-texture");
            return false;
        }

        const double vram_mb = (static_cast<double>(atlas_size) * atlas_size * 4.0 *
                                (mipmapped ? 1.333 : 1.0)) / (1024.0 * 1024.0);
        LogMsg("[DSTBatch] V4 RT Atlas ready: %dx%d quadtree-64 (%d mips, %.1f MB VRAM, rt_tex=%u, vao=%u, sampler_blit=%d)",
               atlas_size, atlas_size, mip_count, vram_mb, rt_tex, blit_vao, use_es3_sampler_blit ? 1 : 0);
        return true;
    }

    struct PendingRtBlit {
        GLuint src_tex;
        RtAtlasEntry entry;
        int src_max_mip;
        bool src_full_mip_chain;
    };

    template <typename RestoreVao0Fn>
    void ExecuteBlitBatch(const std::vector<PendingRtBlit>& batch,
                          GLuint* batch_unit_tex, int batch_unit_count,
                          int active_tex_unit, const GLuint* bound_tex_2d,
                          GLuint orig_vao, GLuint orig_vbo, GLuint orig_ibo, GLuint orig_prog,
                          const RtSavedGLState& saved_gl,
                          RestoreVao0Fn&& restore_vao0) {
        if (!ready || rt_tex == 0 || batch.empty()) return;

        // Avoid FBO read/write feedback loop if rt_tex is bound on any texture unit
        for (int s = 0; s < batch_unit_count; ++s) {
            if (batch_unit_tex[s] == rt_tex) {
                real_glActiveTexture(GL_TEXTURE0 + 6 + s);
                real_glBindTexture(GL_TEXTURE_2D, 0);
                batch_unit_tex[s] = 0;
            }
        }
        for (int u = 0; u < 6; ++u) {
            if (bound_tex_2d[u] == rt_tex) {
                real_glActiveTexture(GL_TEXTURE0 + u);
                real_glBindTexture(GL_TEXTURE_2D, 0);
            }
        }

        bool any_needs_clear = false;
        for (const auto& item : batch) {
            if (item.entry.pw < item.entry.rw || item.entry.ph < item.entry.rh) {
                any_needs_clear = true;
                break;
            }
        }

        // Read cached GL state from ThreadGLState (avoiding synchronous driver glGet* stalls!)
        GLint prev_fbo = 0;
        if (saved_gl.fbo_known) prev_fbo = static_cast<GLint>(saved_gl.bound_fbo);
        else real_glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);

        GLint prev_vp[4] = {0, 0, 0, 0};
        if (saved_gl.vp_known) std::memcpy(prev_vp, saved_gl.viewport, sizeof(prev_vp));
        else real_glGetIntegerv(GL_VIEWPORT, prev_vp);

        GLint prev_sc[4] = {0, 0, 0, 0};
        if (saved_gl.sc_known) std::memcpy(prev_sc, saved_gl.scissor, sizeof(prev_sc));
        else real_glGetIntegerv(GL_SCISSOR_BOX, prev_sc);

        GLfloat prev_cc[4] = {0, 0, 0, 0};
        if (any_needs_clear) {
            real_glGetFloatv(GL_COLOR_CLEAR_VALUE, prev_cc);
        }

        GLboolean prev_cm[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
        if (saved_gl.has_color_mask) std::memcpy(prev_cm, saved_gl.cm, sizeof(prev_cm));
        else real_glGetBooleanv(GL_COLOR_WRITEMASK, prev_cm);

        GLboolean prev_dm = GL_TRUE;
        if (saved_gl.has_depth_mask) prev_dm = saved_gl.depth_mask;
        else real_glGetBooleanv(GL_DEPTH_WRITEMASK, &prev_dm);

        const GLboolean prev_blend = (saved_gl.blend >= 0) ? static_cast<GLboolean>(saved_gl.blend) : real_glIsEnabled(GL_BLEND);
        const GLboolean prev_depth = (saved_gl.depth_test >= 0) ? static_cast<GLboolean>(saved_gl.depth_test) : real_glIsEnabled(GL_DEPTH_TEST);
        const GLboolean prev_cull = (saved_gl.cull_face >= 0) ? static_cast<GLboolean>(saved_gl.cull_face) : real_glIsEnabled(GL_CULL_FACE);
        const GLboolean prev_scissor = (saved_gl.scissor_test >= 0) ? static_cast<GLboolean>(saved_gl.scissor_test) : real_glIsEnabled(GL_SCISSOR_TEST);
        const GLboolean prev_stencil = (saved_gl.stencil_test >= 0) ? static_cast<GLboolean>(saved_gl.stencil_test) : real_glIsEnabled(GL_STENCIL_TEST);

        if (prev_blend) real_glDisable(GL_BLEND);
        if (prev_depth) real_glDisable(GL_DEPTH_TEST);
        if (prev_cull) real_glDisable(GL_CULL_FACE);
        if (prev_stencil) real_glDisable(GL_STENCIL_TEST);
        if (!prev_scissor) real_glEnable(GL_SCISSOR_TEST);
        if (!prev_cm[0] || !prev_cm[1] || !prev_cm[2] || !prev_cm[3]) {
            real_glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        }
        if (prev_dm) real_glDepthMask(GL_FALSE);
        if (any_needs_clear) real_glClearColor(0.0f, 0.0f, 0.0f, 0.0f);

        const int scratch_slot = (batch_unit_count > 0) ? (batch_unit_count - 1) : 0;
        const int scratch_unit = 6 + scratch_slot;
        real_glActiveTexture(GL_TEXTURE0 + scratch_unit);

        real_glBindFramebuffer(GL_FRAMEBUFFER, atlas_fbo);
        real_glUseProgram(blit_prog);
        if (u_blit_src >= 0) {
            real_glUniform1i(u_blit_src, scratch_unit);
        }

        if (blit_vao != 0 && blit_bind_vao_fn) {
            blit_bind_vao_fn(blit_vao);
        } else {
            if (orig_vao != 0 && real_glBindVertexArray) {
                real_glBindVertexArray(0);
            }
            real_glBindBuffer(GL_ARRAY_BUFFER, blit_vbo);
            real_glEnableVertexAttribArray(0);
            real_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void*>(0));
            real_glEnableVertexAttribArray(1);
            real_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<const void*>(8));
        }

        const int mip_count = mipmapped ? kRtAtlasMipLevels : 1;

        struct SavedSrcParams {
            bool mutated = false;
            GLint base = 0, max = 1000, minf = GL_LINEAR, magf = GL_LINEAR;
            GLint wraps = GL_CLAMP_TO_EDGE, wrapt = GL_CLAMP_TO_EDGE;
        };
        std::vector<SavedSrcParams> saved_params(batch.size());
        for (size_t i = 0; i < batch.size(); ++i) {
            const bool can_use_sampler_obj =
                use_es3_sampler_blit &&
                (!mipmapped || batch[i].src_max_mip == 0 || batch[i].src_full_mip_chain);
            if (can_use_sampler_obj) {
                continue;
            }
            real_glBindTexture(GL_TEXTURE_2D, batch[i].src_tex);
            auto& sp = saved_params[i];
            sp.mutated = true;
            if (mipmapped) {
                real_glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &sp.base);
                real_glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &sp.max);
            }
            real_glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &sp.minf);
            real_glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &sp.magf);
            real_glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &sp.wraps);
            real_glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &sp.wrapt);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        }

        GLuint bound_sampler = 0;
        float last_lod = -1.0f;

        for (int L = 0; L < mip_count; ++L) {
            real_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rt_tex, L);
            for (size_t i = 0; i < batch.size(); ++i) {
                const RtAtlasEntry& e = batch[i].entry;
                const int mx = e.rx >> L;
                const int my = e.ry >> L;
                const int mw = std::max(1, e.pw >> L);
                const int mh = std::max(1, e.ph >> L);
                const int clear_w = std::max(1, e.rw >> L);
                const int clear_h = std::max(1, e.rh >> L);
                const int src_L = mipmapped ? std::min(L, batch[i].src_max_mip) : 0;

                real_glBindTexture(GL_TEXTURE_2D, batch[i].src_tex);
                if (!saved_params[i].mutated) {
                    const GLuint want_sampler =
                        (src_L == 0 || batch[i].src_max_mip == 0) ? blit_sampler_nomip : blit_sampler_mip;
                    if (bound_sampler != want_sampler) {
                        real_glBindSampler(static_cast<GLuint>(scratch_unit), want_sampler);
                        bound_sampler = want_sampler;
                    }
                    const float lod_f = static_cast<float>(src_L);
                    if (u_blit_lod >= 0 && last_lod != lod_f) {
                        real_glUniform1f(u_blit_lod, lod_f);
                        last_lod = lod_f;
                    }
                } else {
                    if (bound_sampler != 0) {
                        real_glBindSampler(static_cast<GLuint>(scratch_unit), 0);
                        bound_sampler = 0;
                    }
                    if (mipmapped) {
                        real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, src_L);
                        real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, src_L);
                        if (u_blit_lod >= 0 && last_lod != 0.0f) {
                            real_glUniform1f(u_blit_lod, 0.0f);
                            last_lod = 0.0f;
                        }
                    }
                }
                if (mw < clear_w || mh < clear_h) {
                    real_glScissor(mx, my, clear_w, clear_h);
                    real_glClear(GL_COLOR_BUFFER_BIT);
                }
                real_glScissor(mx, my, mw, mh);
                real_glViewport(mx, my, mw, mh);
                real_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            }
        }

        if (bound_sampler != 0) {
            real_glBindSampler(static_cast<GLuint>(scratch_unit), 0);
        }

        for (size_t i = 0; i < batch.size(); ++i) {
            if (!saved_params[i].mutated) continue;
            real_glBindTexture(GL_TEXTURE_2D, batch[i].src_tex);
            const auto& sp = saved_params[i];
            if (mipmapped) {
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, sp.base);
                real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, sp.max);
            }
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, sp.minf);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, sp.magf);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, sp.wraps);
            real_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, sp.wrapt);
        }
        if (batch_unit_count > 0) {
            batch_unit_tex[scratch_slot] = batch.back().src_tex;
        }

        real_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        real_glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));

        if (blit_vao != 0 && blit_bind_vao_fn) {
            blit_bind_vao_fn(orig_vao);
        } else {
            restore_vao0();
            if (orig_vao != 0 && real_glBindVertexArray) {
                real_glBindVertexArray(orig_vao);
            }
        }
        real_glUseProgram(orig_prog);
        real_glBindBuffer(GL_ARRAY_BUFFER, orig_vbo);
        if (orig_vao == 0) {
            real_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, orig_ibo);
        }

        if (any_needs_clear) {
            real_glClearColor(prev_cc[0], prev_cc[1], prev_cc[2], prev_cc[3]);
        }
        if (!prev_cm[0] || !prev_cm[1] || !prev_cm[2] || !prev_cm[3]) {
            real_glColorMask(prev_cm[0], prev_cm[1], prev_cm[2], prev_cm[3]);
        }
        if (prev_dm) real_glDepthMask(GL_TRUE);
        real_glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
        real_glScissor(prev_sc[0], prev_sc[1], prev_sc[2], prev_sc[3]);
        if (prev_blend) real_glEnable(GL_BLEND);
        if (prev_depth) real_glEnable(GL_DEPTH_TEST);
        if (prev_cull) real_glEnable(GL_CULL_FACE);
        if (!prev_scissor) real_glDisable(GL_SCISSOR_TEST);
        if (prev_stencil) real_glEnable(GL_STENCIL_TEST);

        for (int u = 0; u < 6; ++u) {
            if (bound_tex_2d[u] == rt_tex) {
                real_glActiveTexture(GL_TEXTURE0 + u);
                real_glBindTexture(GL_TEXTURE_2D, bound_tex_2d[u]);
            }
        }
        real_glActiveTexture(GL_TEXTURE0 + active_tex_unit);
    }

    template <typename RestoreVao0Fn>
    void TickEndOfFrame(uint64_t cur_frame, SharedTexTracking& tracking,
                        GLuint* batch_unit_tex, int batch_unit_count,
                        int active_tex_unit, const GLuint* bound_tex_2d,
                        GLuint orig_vao, GLuint orig_vbo, GLuint orig_ibo, GLuint orig_prog,
                        const RtSavedGLState& saved_gl,
                        RestoreVao0Fn&& restore_vao0) {
        if (!frame_candidates.empty() &&
            EnsureInitGL(active_tex_unit, bound_tex_2d, orig_vao, orig_vbo, saved_gl)) {
            struct Cand { GLuint tex; uint32_t draws; };
            std::vector<Cand> ready_list;
            ready_list.reserve(frame_candidates.size());

            for (GLuint tex : frame_candidates) {
                RtHotCandidate* hc = nullptr;
                if (tex < kAtlasFastTexSlots) {
                    hc = &hot_fast[tex];
                } else {
                    auto it_hc = hot_overflow.find(tex);
                    if (it_hc != hot_overflow.end()) hc = &it_hc->second;
                }
                if (!hc) continue;
                const uint32_t draws = hc->draws_in_frame;
                const bool is_hot = (hc->seen_frames >= 2 || draws >= 4);
                hc->draws_in_frame = 0;
                if (!is_hot) continue;
                ready_list.push_back(Cand{tex, draws});
            }

            std::sort(ready_list.begin(), ready_list.end(),
                      [](const Cand& a, const Cand& b) { return a.draws > b.draws; });

            std::vector<PendingRtBlit> pending_blits;
            pending_blits.reserve(kRtMaxBlitsPerFrame);
            bool no_evictable = false;

            for (const Cand& c : ready_list) {
                if (static_cast<int>(pending_blits.size()) >= kRtMaxBlitsPerFrame) break;
                const GLuint tex = c.tex;

                const TextureMeta meta = tracking.LookupMeta(tex);
                if (!meta.level0_seen || meta.is_fbo_target ||
                    meta.width < 32 || meta.height < 32 ||
                    meta.width > 2048 || meta.height > 2048) {
                    continue;
                }

                const int alloc_w = RoundUpPow2(std::max(kDxt5MinLeafSize, meta.width));
                const int alloc_h = RoundUpPow2(std::max(kDxt5MinLeafSize, meta.height));
                if (!IsEligibleDxt5Dim(alloc_w, alloc_h, atlas_size)) {
                    continue;
                }

                RtAtlasEntry* cur = FindResident(tex);
                if (cur != nullptr && cur->generation == meta.generation) continue;
                if (cur != nullptr) InvalidateTexture(tex);

                const uint64_t req_area = static_cast<uint64_t>(alloc_w) * static_cast<uint64_t>(alloc_h);
                if (no_evictable && alloc.FreeArea() < req_area) {
                    continue;
                }

                QuadtreeRectAllocator::Rect rect;
                bool placed = alloc.Allocate(alloc_w, alloc_h, rect);
                for (int ev = 0; !placed && !no_evictable && ev < 16; ++ev) {
                    if (!EvictOldest(cur_frame, c.draws)) {
                        no_evictable = true;
                        break;
                    }
                    placed = alloc.Allocate(alloc_w, alloc_h, rect);
                }
                if (!placed) continue;

                RtAtlasEntry e;
                e.src_tex = tex;
                e.rx = rect.x;
                e.ry = rect.y;
                e.rw = rect.w;
                e.rh = rect.h;
                e.node_idx = rect.node_idx;
                e.pw = meta.width;
                e.ph = meta.height;
                e.uv.u0 = static_cast<float>(rect.x) / static_cast<float>(atlas_size);
                e.uv.v0 = static_cast<float>(rect.y) / static_cast<float>(atlas_size);
                e.uv.du = static_cast<float>(meta.width) / static_cast<float>(atlas_size);
                e.uv.dv = static_cast<float>(meta.height) / static_cast<float>(atlas_size);
                const float hu = (meta.width > 0) ? (0.5f / static_cast<float>(meta.width)) : 0.0f;
                const float hv = (meta.height > 0) ? (0.5f / static_cast<float>(meta.height)) : 0.0f;
                e.uv.min_u = (hu < 0.5f) ? hu : 0.0f;
                e.uv.max_u = 1.0f - e.uv.min_u;
                e.uv.min_v = (hv < 0.5f) ? hv : 0.0f;
                e.uv.max_v = 1.0f - e.uv.min_v;
                e.generation = meta.generation;
                e.last_used_frame = cur_frame;
                e.est_draws = c.draws;
                e.active = true;

                RtAtlasEntry& stored = residents[tex];
                stored = e;
                if (tex < kAtlasFastTexSlots) resident_fast[tex] = &stored;
                pending_blits.push_back(PendingRtBlit{tex, e, meta.max_mip_seen, meta.HasFullMipChain()});
                total_blits++;
            }

            if (!pending_blits.empty()) {
                ExecuteBlitBatch(pending_blits,
                                 batch_unit_tex, batch_unit_count,
                                 active_tex_unit, bound_tex_2d,
                                 orig_vao, orig_vbo, orig_ibo, orig_prog,
                                 saved_gl,
                                 restore_vao0);
            }
        }
        frame_candidates.clear();

        if (cur_frame % 60 == 0 && !hot_overflow.empty()) {
            for (auto it = hot_overflow.begin(); it != hot_overflow.end();) {
                if (cur_frame > it->second.last_frame && (cur_frame - it->second.last_frame) > 300) {
                    it = hot_overflow.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }
};

} // namespace dst::batch::v4
