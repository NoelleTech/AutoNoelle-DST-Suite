#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    #include <emmintrin.h>
    #define DST_ATLAS_SSE2 1
#else
    #define DST_ATLAS_SSE2 0
#endif

struct AtlasUvRemap {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float du = 0.0f;
    float dv = 0.0f;
    float min_u = 0.0f;
    float max_u = 1.0f;
    float min_v = 0.0f;
    float max_v = 1.0f;
};

inline bool Dxt5BlockEqual(const uint8_t* a, const uint8_t* b) {
    uint64_t a0, a1, b0, b1;
    std::memcpy(&a0, a, 8);
    std::memcpy(&a1, a + 8, 8);
    std::memcpy(&b0, b, 8);
    std::memcpy(&b1, b + 8, 8);
    return (a0 == b0) && (a1 == b1);
}

inline bool Dxt5RleCompress(const uint8_t* src, size_t src_bytes, std::vector<uint8_t>& out) {
    out.clear();
    if (!src || src_bytes == 0 || (src_bytes & 15u) != 0) return false;
    const size_t nblocks = src_bytes >> 4;
    if (nblocks < 4) return false;

    out.reserve(src_bytes / 2);
    size_t i = 0;
    while (i < nblocks) {
        size_t run = 1;
        while (i + run < nblocks && run < 32768u &&
               Dxt5BlockEqual(src + (i << 4), src + ((i + run) << 4))) {
            run++;
        }
        if (run >= 2) {
            if (out.size() + 18u >= src_bytes) {
                out.clear();
                return false;
            }
            const uint16_t hdr = static_cast<uint16_t>(0x8000u | (run - 1u));
            const size_t pos = out.size();
            out.resize(pos + 18u);
            std::memcpy(out.data() + pos, &hdr, 2);
            std::memcpy(out.data() + pos + 2, src + (i << 4), 16);
            i += run;
            continue;
        }

        const size_t lit_start = i;
        i++;
        while (i < nblocks && (i - lit_start) < 32768u) {
            if (i + 1 < nblocks && Dxt5BlockEqual(src + (i << 4), src + ((i + 1) << 4))) {
                break;
            }
            i++;
        }
        const size_t lit_cnt = i - lit_start;
        const size_t lit_bytes = lit_cnt << 4;
        if (out.size() + 2u + lit_bytes >= src_bytes) {
            out.clear();
            return false;
        }
        const uint16_t hdr = static_cast<uint16_t>(lit_cnt - 1u);
        const size_t pos = out.size();
        out.resize(pos + 2u + lit_bytes);
        std::memcpy(out.data() + pos, &hdr, 2);
        std::memcpy(out.data() + pos + 2, src + (lit_start << 4), lit_bytes);
    }
    return !out.empty() && out.size() < src_bytes;
}

inline bool Dxt5RleDecompress(const uint8_t* src, size_t src_bytes, size_t expected_bytes, std::vector<uint8_t>& out) {
    out.resize(expected_bytes);
    if (expected_bytes == 0) return true;
    if (!src || src_bytes == 0 || (expected_bytes & 15u) != 0) return false;

    size_t sp = 0;
    size_t dp = 0;
    while (sp + 2u <= src_bytes) {
        uint16_t hdr = 0;
        std::memcpy(&hdr, src + sp, 2);
        sp += 2u;
        const size_t cnt = static_cast<size_t>(hdr & 0x7FFFu) + 1u;
        const size_t bytes = cnt << 4;
        if (dp + bytes > expected_bytes) return false;
        if (hdr & 0x8000u) {
            if (sp + 16u > src_bytes) return false;
            const uint8_t* blk = src + sp;
            sp += 16u;
            uint8_t* dst = out.data() + dp;
#if DST_ATLAS_SSE2
            const __m128i vblk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(blk));
            size_t k = 0;
            for (; k + 4 <= cnt; k += 4) {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + ((k + 0) << 4)), vblk);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + ((k + 1) << 4)), vblk);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + ((k + 2) << 4)), vblk);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + ((k + 3) << 4)), vblk);
            }
            for (; k < cnt; ++k) {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + (k << 4)), vblk);
            }
#else
            for (size_t k = 0; k < cnt; ++k) {
                std::memcpy(dst + (k << 4), blk, 16);
            }
#endif
            dp += bytes;
        } else {
            if (sp + bytes > src_bytes) return false;
            std::memcpy(out.data() + dp, src + sp, bytes);
            sp += bytes;
            dp += bytes;
        }
    }
    return sp == src_bytes && dp == expected_bytes;
}

static constexpr int kDxt5MinLeafSize = 64;
static constexpr int kDxt5MaxTexDim = 2048;
static constexpr int kDxt5MipLevels = 5;

inline bool IsPowerOfTwo(int v) {
    return v > 0 && (v & (v - 1)) == 0;
}

inline int RoundUpPow2(int v) {
    if (v <= 1) return 1;
    unsigned u = static_cast<unsigned>(v - 1);
    u |= u >> 1;
    u |= u >> 2;
    u |= u >> 4;
    u |= u >> 8;
    u |= u >> 16;
    return static_cast<int>(u + 1u);
}

inline bool IsEligibleDxt5Dim(int w, int h, int atlas_size) {
    return IsPowerOfTwo(w) && IsPowerOfTwo(h) &&
           w >= kDxt5MinLeafSize && h >= kDxt5MinLeafSize &&
           w <= kDxt5MaxTexDim && h <= kDxt5MaxTexDim &&
           w <= atlas_size && h <= atlas_size;
}

inline size_t Dxt5MipBytes(int w, int h) {
    const size_t bw = static_cast<size_t>((std::max(1, w) + 3) / 4);
    const size_t bh = static_cast<size_t>((std::max(1, h) + 3) / 4);
    return bw * bh * 16u;
}

inline void ComputeDxt5UV(float u, float v,
                          float u0, float v0, float du, float dv,
                          int pw, int ph,
                          float& out_u, float& out_v) {
    const float hu = (pw > 0) ? (0.5f / static_cast<float>(pw)) : 0.0f;
    const float hv = (ph > 0) ? (0.5f / static_cast<float>(ph)) : 0.0f;
    const float min_u = (hu < 0.5f) ? hu : 0.0f;
    const float max_u = 1.0f - min_u;
    const float min_v = (hv < 0.5f) ? hv : 0.0f;
    const float max_v = 1.0f - min_v;
    const float cu = (u < min_u) ? min_u : ((u > max_u) ? max_u : u);
    const float cv = (v < min_v) ? min_v : ((v > max_v) ? max_v : v);
    out_u = u0 + cu * du;
    out_v = v0 + cv * dv;
}

class QuadtreeRectAllocator {
public:
    struct Rect {
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        int node_idx = -1;
    };

    void Reset(int size) {
        nodes_.clear();
        free_nodes_.clear();
        atlas_size_ = size;
        if (size <= 0 || !IsPowerOfTwo(size)) {
            atlas_size_ = 0;
            return;
        }
        Node root;
        root.x = 0;
        root.y = 0;
        root.w = size;
        root.h = size;
        root.parent = -1;
        root.child[0] = -1;
        root.child[1] = -1;
        root.occupied = false;
        root.free_area = static_cast<uint64_t>(size) * static_cast<uint64_t>(size);
        root.max_free_w = size;
        root.max_free_h = size;
        nodes_.push_back(root);
    }

    bool Allocate(int req_w, int req_h, Rect& out) {
        if (atlas_size_ <= 0 || nodes_.empty() || !IsEligibleDxt5Dim(req_w, req_h, atlas_size_)) {
            return false;
        }
        const uint64_t req_area = static_cast<uint64_t>(req_w) * static_cast<uint64_t>(req_h);
        int best_idx = -1;
        uint64_t best_area = UINT64_MAX;
        FindBestLeaf(0, req_w, req_h, req_area, best_idx, best_area);
        if (best_idx < 0) {
            return false;
        }

        int cur = best_idx;
        while (nodes_[cur].w > req_w || nodes_[cur].h > req_h) {
            const int x = nodes_[cur].x;
            const int y = nodes_[cur].y;
            const int w = nodes_[cur].w;
            const int h = nodes_[cur].h;
            const bool split_x = (w > req_w) && (h == req_h || w >= h);

            const int c0 = AllocNode();
            const int c1 = AllocNode();

            nodes_[cur].child[0] = c0;
            nodes_[cur].child[1] = c1;
            nodes_[cur].occupied = false;

            if (split_x) {
                const int hw = w >> 1;
                InitLeaf(c0, cur, x, y, hw, h);
                InitLeaf(c1, cur, x + hw, y, hw, h);
            } else {
                const int hh = h >> 1;
                InitLeaf(c0, cur, x, y, w, hh);
                InitLeaf(c1, cur, x, y + hh, w, hh);
            }
            cur = c0;
        }

        nodes_[cur].occupied = true;
        nodes_[cur].free_area = 0;
        nodes_[cur].max_free_w = 0;
        nodes_[cur].max_free_h = 0;
        PropagateUp(nodes_[cur].parent);

        out.x = nodes_[cur].x;
        out.y = nodes_[cur].y;
        out.w = nodes_[cur].w;
        out.h = nodes_[cur].h;
        out.node_idx = cur;
        return true;
    }

    void Free(int node_idx) {
        if (node_idx < 0 || static_cast<size_t>(node_idx) >= nodes_.size()) {
            return;
        }
        Node& n = nodes_[node_idx];
        if (!n.IsLeaf() || !n.occupied) {
            return;
        }
        n.occupied = false;
        n.SetFreeLeafStats();

        int p = n.parent;
        while (p >= 0) {
            const int c0 = nodes_[p].child[0];
            const int c1 = nodes_[p].child[1];
            if (c0 >= 0 && c1 >= 0 &&
                nodes_[c0].IsLeaf() && !nodes_[c0].occupied &&
                nodes_[c1].IsLeaf() && !nodes_[c1].occupied) {
                nodes_[c0].parent = -1;
                nodes_[c1].parent = -1;
                free_nodes_.push_back(c1);
                free_nodes_.push_back(c0);
                nodes_[p].child[0] = -1;
                nodes_[p].child[1] = -1;
                nodes_[p].occupied = false;
                nodes_[p].SetFreeLeafStats();
                p = nodes_[p].parent;
            } else {
                PropagateUp(p);
                break;
            }
        }
    }

    uint64_t FreeArea() const {
        return nodes_.empty() ? 0 : nodes_[0].free_area;
    }

    uint64_t UsedArea() const {
        return TotalArea() - FreeArea();
    }

    uint64_t TotalArea() const {
        return static_cast<uint64_t>(atlas_size_) * static_cast<uint64_t>(atlas_size_);
    }

    int Size() const {
        return atlas_size_;
    }

private:
    struct Node {
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        int parent = -1;
        int child[2] = {-1, -1};
        bool occupied = false;
        uint64_t free_area = 0;
        int max_free_w = 0;
        int max_free_h = 0;

        bool IsLeaf() const { return child[0] < 0; }

        void SetFreeLeafStats() {
            free_area = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
            max_free_w = w;
            max_free_h = h;
        }
    };

    int atlas_size_ = 0;
    std::vector<Node> nodes_;
    std::vector<int> free_nodes_;

    int AllocNode() {
        if (!free_nodes_.empty()) {
            const int idx = free_nodes_.back();
            free_nodes_.pop_back();
            return idx;
        }
        nodes_.emplace_back();
        return static_cast<int>(nodes_.size() - 1);
    }

    void InitLeaf(int idx, int parent, int x, int y, int w, int h) {
        Node& n = nodes_[idx];
        n.x = x;
        n.y = y;
        n.w = w;
        n.h = h;
        n.parent = parent;
        n.child[0] = -1;
        n.child[1] = -1;
        n.occupied = false;
        n.SetFreeLeafStats();
    }

    void FindBestLeaf(int idx, int req_w, int req_h, uint64_t req_area,
                      int& best_idx, uint64_t& best_area) const {
        const Node& n = nodes_[idx];
        if (n.free_area < req_area || n.max_free_w < req_w || n.max_free_h < req_h) {
            return;
        }
        if (n.IsLeaf()) {
            const uint64_t a = static_cast<uint64_t>(n.w) * static_cast<uint64_t>(n.h);
            if (best_idx < 0 || a < best_area ||
                (a == best_area && (n.y < nodes_[best_idx].y ||
                                    (n.y == nodes_[best_idx].y && n.x < nodes_[best_idx].x)))) {
                best_idx = idx;
                best_area = a;
            }
            return;
        }
        if (n.child[0] >= 0) {
            FindBestLeaf(n.child[0], req_w, req_h, req_area, best_idx, best_area);
        }
        if (n.child[1] >= 0) {
            FindBestLeaf(n.child[1], req_w, req_h, req_area, best_idx, best_area);
        }
    }

    void PropagateUp(int p) {
        while (p >= 0) {
            Node& np = nodes_[p];
            const Node& c0 = nodes_[np.child[0]];
            const Node& c1 = nodes_[np.child[1]];
            np.free_area = c0.free_area + c1.free_area;
            np.max_free_w = std::max(c0.max_free_w, c1.max_free_w);
            np.max_free_h = std::max(c0.max_free_h, c1.max_free_h);
            p = np.parent;
        }
    }
};
