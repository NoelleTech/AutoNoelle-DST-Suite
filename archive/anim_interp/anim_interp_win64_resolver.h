#pragma once

#include "anim_interp_math.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace dst::anim_interp {

struct SectionView {
    const uint8_t* bytes = nullptr;
    uint64_t va = 0;
    size_t size = 0;

    bool Valid() const { return bytes != nullptr && size > 0; }

    bool Contains(uint64_t addr, size_t len = 1) const {
        if (!Valid() || len == 0 || addr < va) return false;
        const uint64_t off = addr - va;
        return off <= size && len <= size - static_cast<size_t>(off);
    }

    const uint8_t* PtrAt(uint64_t addr, size_t len = 1) const {
        if (!Contains(addr, len)) return nullptr;
        return bytes + static_cast<size_t>(addr - va);
    }

    bool ReadU32(uint64_t addr, uint32_t& out) const {
        const uint8_t* p = PtrAt(addr, 4);
        if (!p) return false;
        std::memcpy(&out, p, 4);
        return true;
    }

    bool ReadI32(uint64_t addr, int32_t& out) const {
        const uint8_t* p = PtrAt(addr, 4);
        if (!p) return false;
        std::memcpy(&out, p, 4);
        return true;
    }

    bool ReadU64(uint64_t addr, uint64_t& out) const {
        const uint8_t* p = PtrAt(addr, 8);
        if (!p) return false;
        std::memcpy(&out, p, 8);
        return true;
    }
};

struct AnimOffsets {
    size_t anim_state_entity = 0;
    size_t anim_state_cur_time = 0;
    size_t anim_state_delta_mult = 0;
    size_t anim_state_loop_mode = 0;
    size_t anim_state_paused = 0;
    size_t anim_state_anim_inst = 0;
    size_t anim_state_animate_while_paused = 0;
    size_t entity_sim = 0;
    size_t entity_is_paused = 0;
    size_t anim_inst_time = 0;
    size_t render_node_anim = 0;
    size_t render_node_mode = 0;
    size_t render_node_time = 0;
    size_t sim_time_scale = 0;
    size_t sim_tick = 0;
    size_t sim_accum = 0;
};

struct Win64ResolvedLayout {
    AnimOffsets offsets{};

    uint64_t fn_render_va = 0;
    uint64_t fn_queue_render_va = 0;
    uint64_t fn_update_va = 0;
    uint64_t fn_update_impl_va = 0;

    uint64_t slot_render_va = 0;
    uint64_t slot_update_va = 0;
    uint64_t queue_slots_va[4] = {};
    size_t queue_slot_count = 0;

    bool sim_sync_ok = false;
    uint64_t fn_sim_v30_va = 0;
    uint64_t sim_thunk_slots_va[2] = {};
    uint64_t sim_primary_slots_va[2] = {};
    intptr_t sim_thunk_adj[2] = {};
    size_t sim_slot_count = 0;

    // Diagnostics
    size_t render_matches = 0;
    size_t queue_matches = 0;
    size_t update_matches = 0;
    size_t sim_v30_matches = 0;
    bool render_ctor_vtable_matched = false;
    bool anim_duration_layout_checked = false;
    std::string error;
};

namespace win64_detail {

inline uint32_t LoadU32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

inline int32_t LoadI32(const uint8_t* p) {
    int32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

inline uint64_t LoadU64(const uint8_t* p) {
    uint64_t v = 0;
    std::memcpy(&v, p, 8);
    return v;
}

inline bool IsSaneFieldOffset(size_t off, size_t align = 1, size_t max_off = 0x1000) {
    return off > 0 && off < max_off && (off % align) == 0;
}

inline uint64_t FindUniquePatternVA(const SectionView& sec,
                                    const uint8_t* bytes,
                                    const char* mask,
                                    size_t length,
                                    size_t* out_match_count = nullptr) {
    if (out_match_count) *out_match_count = 0;
    if (!sec.Valid() || !bytes || !mask || length == 0 || sec.size < length) {
        return 0;
    }

    size_t count = 0;
    uint64_t found_va = 0;
    const size_t limit = sec.size - length;
    for (size_t i = 0; i <= limit; ++i) {
        if (mask[0] == 'x' && sec.bytes[i] != bytes[0]) continue;
        bool ok = true;
        for (size_t j = 1; j < length; ++j) {
            if (mask[j] == 'x' && sec.bytes[i + j] != bytes[j]) {
                ok = false;
                break;
            }
        }
        if (ok) {
            found_va = sec.va + static_cast<uint64_t>(i);
            ++count;
        }
    }

    if (out_match_count) *out_match_count = count;
    return count == 1 ? found_va : 0;
}

inline size_t FindPointerSlotsVA(const SectionView& sec,
                                 uint64_t target_va,
                                 uint64_t* out_slots,
                                 size_t max_slots) {
    if (!sec.Valid() || target_va == 0 || sec.size < 8) return 0;

    const uint64_t start_off = (8 - (sec.va & 7u)) & 7u;
    size_t count = 0;
    for (size_t off = static_cast<size_t>(start_off); off + 8 <= sec.size; off += 8) {
        if (LoadU64(sec.bytes + off) == target_va) {
            if (out_slots && count < max_slots) {
                out_slots[count] = sec.va + static_cast<uint64_t>(off);
            }
            ++count;
        }
    }
    return count;
}

inline uint64_t FindUniquePointerSlotVA(const SectionView& sec,
                                        uint64_t target_va,
                                        size_t* out_match_count = nullptr) {
    uint64_t slot = 0;
    const size_t count = FindPointerSlotsVA(sec, target_va, &slot, 1);
    if (out_match_count) *out_match_count = count;
    return count == 1 ? slot : 0;
}

inline bool ReadPrintableCString(const SectionView& rdata, uint64_t va, std::string& out) {
    out.clear();
    if (!rdata.Contains(va, 2)) return false;
    const size_t start = static_cast<size_t>(va - rdata.va);
    const size_t max_len = std::min<size_t>(128, rdata.size - start);
    size_t len = 0;
    while (len < max_len && rdata.bytes[start + len] != 0) {
        const uint8_t c = rdata.bytes[start + len];
        if (c < 0x20 || c >= 0x7f) return false;
        ++len;
    }
    if (len == 0 || len == max_len) return false;
    out.assign(reinterpret_cast<const char*>(rdata.bytes + start), len);
    return true;
}

struct LuaMethodEntry {
    std::string name;
    uint64_t fn_va = 0;
};

// DST binds Lua userdata methods in static 24-byte-stride tables in .data:
//   struct { const char* name; lua_CFunction fn; uint64_t pad_or_flags; };
// Anchoring on a unique method name lets us walk the entire owning class table cleanly.
inline bool FindLuaMethodTable(const SectionView& text,
                               const SectionView& rdata,
                               const SectionView& data,
                               const char* anchor_name,
                               std::vector<LuaMethodEntry>& out_table) {
    out_table.clear();
    if (!text.Valid() || !rdata.Valid() || !data.Valid() || !anchor_name) return false;

    const size_t name_len = std::strlen(anchor_name);
    if (name_len == 0 || rdata.size < name_len + 1) return false;

    uint64_t anchor_entry_va = 0;
    size_t anchor_hits = 0;

    const size_t limit = rdata.size - (name_len + 1);
    for (size_t i = 0; i <= limit; ++i) {
        if (rdata.bytes[i] != static_cast<uint8_t>(anchor_name[0])) continue;
        if (rdata.bytes[i + name_len] != 0) continue;
        if (std::memcmp(rdata.bytes + i, anchor_name, name_len) != 0) continue;

        const uint64_t str_va = rdata.va + static_cast<uint64_t>(i);
        uint64_t refs[4] = {};
        const size_t ref_cnt = FindPointerSlotsVA(data, str_va, refs, 4);
        for (size_t r = 0; r < ref_cnt && r < 4; ++r) {
            uint64_t fn_va = 0;
            if (data.ReadU64(refs[r] + 8, fn_va) && text.Contains(fn_va, 4)) {
                anchor_entry_va = refs[r];
                ++anchor_hits;
            }
        }
    }

    if (anchor_hits != 1 || anchor_entry_va == 0) {
        return false;
    }

    constexpr uint64_t kEntryStride = 0x18;
    std::string tmp;
    uint64_t cur = anchor_entry_va;
    while (cur >= data.va + kEntryStride) {
        const uint64_t prev = cur - kEntryStride;
        uint64_t nm_va = 0;
        uint64_t fn_va = 0;
        if (!data.ReadU64(prev, nm_va) || !data.ReadU64(prev + 8, fn_va)) break;
        if (!ReadPrintableCString(rdata, nm_va, tmp) || !text.Contains(fn_va, 4)) break;
        cur = prev;
    }

    while (data.Contains(cur, 16)) {
        uint64_t nm_va = 0;
        uint64_t fn_va = 0;
        if (!data.ReadU64(cur, nm_va) || !data.ReadU64(cur + 8, fn_va)) break;
        if (!ReadPrintableCString(rdata, nm_va, tmp) || !text.Contains(fn_va, 4)) break;
        out_table.push_back({tmp, fn_va});
        cur += kEntryStride;
    }

    return !out_table.empty();
}

inline uint64_t LookupLuaMethod(const std::vector<LuaMethodEntry>& table, const char* name) {
    for (const auto& e : table) {
        if (e.name == name) return e.fn_va;
    }
    return 0;
}

inline bool ReadModRMDisp(const uint8_t* p,
                          size_t avail,
                          uint8_t modrm_disp8,
                          uint8_t modrm_disp32,
                          size_t& out_disp,
                          size_t& out_len) {
    if (avail >= 2 && p[0] == modrm_disp8) {
        const int8_t d = static_cast<int8_t>(p[1]);
        if (d <= 0) return false;
        out_disp = static_cast<size_t>(d);
        out_len = 2;
        return true;
    }
    if (avail >= 5 && p[0] == modrm_disp32) {
        const int32_t d = LoadI32(p + 1);
        if (d <= 0) return false;
        out_disp = static_cast<size_t>(d);
        out_len = 5;
        return true;
    }
    return false;
}

// AnimState Lua wrappers load `rcx = proxy->anim_state` (`mov rcx, [r?+8]`) and then `call rel32`.
inline uint64_t FollowAnimStateLuaCallee(const SectionView& text, uint64_t lua_fn_va) {
    if (!text.Contains(lua_fn_va, 16)) return 0;
    const size_t avail = std::min<size_t>(96, static_cast<size_t>(text.va + text.size - lua_fn_va));
    const uint8_t* b = text.PtrAt(lua_fn_va, avail);
    if (!b) return 0;

    for (size_t i = 0; i + 10 <= avail; ++i) {
        // 48 8b (48|49|4b|4e|4f) 08  -> mov rcx, [rax|rcx|rbx|rsi|rdi + 8]
        if (b[i] == 0x48 && b[i + 1] == 0x8b && b[i + 3] == 0x08 &&
            (b[i + 2] == 0x48 || b[i + 2] == 0x49 || b[i + 2] == 0x4b ||
             b[i + 2] == 0x4e || b[i + 2] == 0x4f)) {
            const size_t search_end = std::min<size_t>(avail, i + 24);
            for (size_t j = i + 4; j + 5 <= search_end; ++j) {
                if (b[j] == 0xe8) {
                    const int32_t rel = LoadI32(b + j + 1);
                    const uint64_t target = static_cast<uint64_t>(
                        static_cast<int64_t>(lua_fn_va + j + 5) + static_cast<int64_t>(rel));
                    if (text.Contains(target, 8)) {
                        return target;
                    }
                }
            }
        }
    }
    return 0;
}

inline bool ExtractAnimStateLuaOffsets(const SectionView& text,
                                       const SectionView& rdata,
                                       const SectionView& data,
                                       AnimOffsets& out_off,
                                       bool& out_duration_checked,
                                       std::string& out_err) {
    out_duration_checked = false;
    std::vector<LuaMethodEntry> tbl;
    if (!FindLuaMethodTable(text, rdata, data, "SetDeltaTimeMultiplier", tbl)) {
        out_err = "Failed to locate AnimState Lua method table";
        return false;
    }

    const uint64_t lua_dm = LookupLuaMethod(tbl, "SetDeltaTimeMultiplier");
    const uint64_t lua_awp = LookupLuaMethod(tbl, "AnimateWhilePaused");
    const uint64_t lua_pause = LookupLuaMethod(tbl, "Pause");
    const uint64_t lua_gcat = LookupLuaMethod(tbl, "GetCurrentAnimationTime");
    const uint64_t lua_set_time = LookupLuaMethod(tbl, "SetTime");
    if (!lua_dm || !lua_awp || !lua_pause || !lua_gcat || !lua_set_time) {
        out_err = "Missing expected methods in AnimState Lua table";
        return false;
    }

    const uint64_t cpp_dm = FollowAnimStateLuaCallee(text, lua_dm);
    const uint64_t cpp_awp = FollowAnimStateLuaCallee(text, lua_awp);
    const uint64_t cpp_pause = FollowAnimStateLuaCallee(text, lua_pause);
    const uint64_t cpp_gcat = FollowAnimStateLuaCallee(text, lua_gcat);
    const uint64_t cpp_set_time = FollowAnimStateLuaCallee(text, lua_set_time);
    if (!cpp_dm || !cpp_awp || !cpp_pause || !cpp_gcat || !cpp_set_time) {
        out_err = "Failed to follow AnimState C++ callees from Lua wrappers";
        return false;
    }

    // 1. SetDeltaTimeMultiplier: movss xmm0, [rcx + off_delta_mult] (f3 0f 10 (41|81))
    {
        const size_t n = std::min<size_t>(32, static_cast<size_t>(text.va + text.size - cpp_dm));
        const uint8_t* b = text.PtrAt(cpp_dm, n);
        bool ok = false;
        for (size_t i = 0; i + 5 <= n; ++i) {
            if (b[i] == 0xf3 && b[i + 1] == 0x0f && b[i + 2] == 0x10) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 3, n - (i + 3), 0x41, 0x81, disp, len) &&
                    IsSaneFieldOffset(disp, 4)) {
                    out_off.anim_state_delta_mult = disp;
                    ok = true;
                    break;
                }
            }
        }
        if (!ok) {
            out_err = "Failed to extract AnimState::m_deltaTimeMultiplier offset";
            return false;
        }
    }

    // 2. AnimateWhilePaused: cmp [rcx + off_awp], dl (38 (51|91))
    {
        const size_t n = std::min<size_t>(32, static_cast<size_t>(text.va + text.size - cpp_awp));
        const uint8_t* b = text.PtrAt(cpp_awp, n);
        bool ok = false;
        for (size_t i = 0; i + 3 <= n; ++i) {
            if (b[i] == 0x38) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 1, n - (i + 1), 0x51, 0x91, disp, len) &&
                    IsSaneFieldOffset(disp, 1)) {
                    out_off.anim_state_animate_while_paused = disp;
                    ok = true;
                    break;
                }
            }
        }
        if (!ok) {
            out_err = "Failed to extract AnimState::m_animateWhilePaused offset";
            return false;
        }
    }

    // 3. Pause: cmp [rcx + off_paused], dl (38 (51|91))
    {
        const size_t n = std::min<size_t>(32, static_cast<size_t>(text.va + text.size - cpp_pause));
        const uint8_t* b = text.PtrAt(cpp_pause, n);
        bool ok = false;
        for (size_t i = 0; i + 3 <= n; ++i) {
            if (b[i] == 0x38) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 1, n - (i + 1), 0x51, 0x91, disp, len) &&
                    IsSaneFieldOffset(disp, 1)) {
                    out_off.anim_state_paused = disp;
                    ok = true;
                    break;
                }
            }
        }
        if (!ok) {
            out_err = "Failed to extract AnimState::m_paused offset";
            return false;
        }
    }

    // 4. GetCurrentAnimationTime:
    //    cmp dword ptr [rcx + off_loop_mode], 1  -> 83 (79|b9) disp 01
    //    mov rax, [rcx + off_anim_inst]          -> 48 8b (41|81) disp
    //    movss xmm0, [rcx + off_cur_time]        -> f3 0f 10 (41|81) disp
    //    (optional sanity check: movss xmm1, [rdx + offsetof(DstAnimation, duration)] -> f3 0f 10 (4a|8a))
    {
        const size_t n = std::min<size_t>(80, static_cast<size_t>(text.va + text.size - cpp_gcat));
        const uint8_t* b = text.PtrAt(cpp_gcat, n);
        bool got_loop = false;
        bool got_inst = false;
        bool got_time = false;

        for (size_t i = 0; i + 4 <= n; ++i) {
            if (!got_loop && b[i] == 0x83) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 1, n - (i + 1), 0x79, 0xb9, disp, len) &&
                    i + 1 + len < n && b[i + 1 + len] == 0x01 &&
                    IsSaneFieldOffset(disp, 4)) {
                    out_off.anim_state_loop_mode = disp;
                    got_loop = true;
                }
            }
            if (!got_inst && b[i] == 0x48 && b[i + 1] == 0x8b) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 2, n - (i + 2), 0x41, 0x81, disp, len) &&
                    IsSaneFieldOffset(disp, 8)) {
                    out_off.anim_state_anim_inst = disp;
                    got_inst = true;
                }
            }
            if (!got_time && i + 5 <= n && b[i] == 0xf3 && b[i + 1] == 0x0f && b[i + 2] == 0x10) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 3, n - (i + 3), 0x41, 0x81, disp, len) &&
                    IsSaneFieldOffset(disp, 4)) {
                    out_off.anim_state_cur_time = disp;
                    got_time = true;
                }
            }
            if (i + 5 <= n && b[i] == 0xf3 && b[i + 1] == 0x0f && b[i + 2] == 0x10) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 3, n - (i + 3), 0x4a, 0x8a, disp, len)) {
                    constexpr size_t kWin64DstAnimationDurationOffset = 0x40;
#if INTPTR_MAX == INT64_MAX
                    static_assert(offsetof(DstAnimation, duration) == kWin64DstAnimationDurationOffset,
                                  "DstAnimation::duration offset must match Win64 layout");
#endif
                    if (disp != kWin64DstAnimationDurationOffset) {
                        out_err = "DstAnimation::duration layout mismatch";
                        return false;
                    }
                    out_duration_checked = true;
                }
            }
        }
        if (!got_loop || !got_inst || !got_time) {
            out_err = "Failed to extract AnimState loop_mode/anim_inst/cur_time offsets";
            return false;
        }
    }

    // 5. Cross-validate cur_time against AnimState::SetTime (`movss [rbx+disp], xmm0` or `[rcx+disp]`)
    {
        const size_t n = std::min<size_t>(80, static_cast<size_t>(text.va + text.size - cpp_set_time));
        const uint8_t* b = text.PtrAt(cpp_set_time, n);
        bool matched = false;
        for (size_t i = 0; i + 5 <= n; ++i) {
            if (b[i] == 0xf3 && b[i + 1] == 0x0f && b[i + 2] == 0x11) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 3, n - (i + 3), 0x43, 0x83, disp, len) ||
                    ReadModRMDisp(b + i + 3, n - (i + 3), 0x41, 0x81, disp, len)) {
                    if (disp == out_off.anim_state_cur_time) {
                        matched = true;
                        break;
                    }
                }
            }
        }
        if (!matched) {
            out_err = "Cross-validation failed: AnimState::SetTime cur_time != GetCurrentAnimationTime";
            return false;
        }
    }

    return true;
}

inline bool ExtractEntityLuaOffsets(const SectionView& text,
                                    const SectionView& rdata,
                                    const SectionView& data,
                                    size_t& out_entity_is_paused,
                                    size_t& out_entity_sim,
                                    std::string& out_err) {
    out_entity_is_paused = 0;
    out_entity_sim = 0;

    std::vector<LuaMethodEntry> tbl;
    if (!FindLuaMethodTable(text, rdata, data, "FrustumCheck", tbl)) {
        out_err = "Failed to locate Entity Lua method table";
        return false;
    }

    const uint64_t lua_is_awake = LookupLuaMethod(tbl, "IsAwake");
    const uint64_t lua_frustum = LookupLuaMethod(tbl, "FrustumCheck");
    if (!lua_is_awake) {
        out_err = "Missing Entity::IsAwake in Lua table";
        return false;
    }

    // Entity::IsAwake: cmp [rax + off_is_paused], dl; sete dl  (38 (50|90) disp 0f 94 c2)
    {
        const size_t n = std::min<size_t>(112, static_cast<size_t>(text.va + text.size - lua_is_awake));
        const uint8_t* b = text.PtrAt(lua_is_awake, n);
        bool ok = false;
        for (size_t i = 0; i + 6 <= n; ++i) {
            if (b[i] == 0x38) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 1, n - (i + 1), 0x50, 0x90, disp, len) &&
                    i + 1 + len + 3 <= n &&
                    b[i + 1 + len] == 0x0f && b[i + 1 + len + 1] == 0x94 && b[i + 1 + len + 2] == 0xc2 &&
                    IsSaneFieldOffset(disp, 1)) {
                    out_entity_is_paused = disp;
                    ok = true;
                    break;
                }
            }
        }
        if (!ok) {
            out_err = "Failed to extract Entity::m_isPaused from Entity::IsAwake";
            return false;
        }
    }

    // Optional (only needed for Sim sync): Entity::FrustumCheck -> mov rax, [rax + off_entity_sim]
    if (lua_frustum) {
        const size_t n = std::min<size_t>(128, static_cast<size_t>(text.va + text.size - lua_frustum));
        const uint8_t* b = text.PtrAt(lua_frustum, n);
        for (size_t i = 0; i + 16 <= n; ++i) {
            // 48 8b 03 48 85 c0 (74 ? | 0f 84 ????) 48 8b (40|80) disp
            if (b[i] == 0x48 && b[i + 1] == 0x8b && b[i + 2] == 0x03 &&
                b[i + 3] == 0x48 && b[i + 4] == 0x85 && b[i + 5] == 0xc0) {
                size_t j = i + 6;
                if (b[j] == 0x74) {
                    j += 2;
                } else if (b[j] == 0x0f && b[j + 1] == 0x84) {
                    j += 6;
                } else {
                    continue;
                }
                if (j + 4 <= n && b[j] == 0x48 && b[j + 1] == 0x8b) {
                    size_t disp = 0, len = 0;
                    if (ReadModRMDisp(b + j + 2, n - (j + 2), 0x40, 0x80, disp, len) &&
                        IsSaneFieldOffset(disp, 8)) {
                        out_entity_sim = disp;
                        break;
                    }
                }
            }
        }
    }

    return true;
}

inline bool ExtractSimOffsets(const SectionView& text,
                              const SectionView& rdata,
                              const SectionView& data,
                              size_t& out_sim_time_scale,
                              size_t& out_sim_tick,
                              size_t& out_sim_accum) {
    out_sim_time_scale = 0;
    out_sim_tick = 0;
    out_sim_accum = 0;

    // 1. Sim::m_timeScale from Lua Sim::GetTimeScale, Sim::m_tick from Lua Sim::GetTick
    std::vector<LuaMethodEntry> tbl;
    if (!FindLuaMethodTable(text, rdata, data, "SetTimeScale", tbl)) {
        return false;
    }
    const uint64_t lua_gts = LookupLuaMethod(tbl, "GetTimeScale");
    const uint64_t lua_gt = LookupLuaMethod(tbl, "GetTick");
    if (!lua_gts || !lua_gt) return false;

    {
        const size_t n = std::min<size_t>(64, static_cast<size_t>(text.va + text.size - lua_gts));
        const uint8_t* b = text.PtrAt(lua_gts, n);
        for (size_t i = 0; i + 5 <= n; ++i) {
            if ((b[i] == 0x66 && b[i + 1] == 0x0f && b[i + 2] == 0x6e) ||
                (b[i] == 0xf3 && b[i + 1] == 0x0f && b[i + 2] == 0x10)) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 3, n - (i + 3), 0x48, 0x88, disp, len) &&
                    IsSaneFieldOffset(disp, 4)) {
                    out_sim_time_scale = disp;
                    break;
                }
            }
        }
    }
    if (out_sim_time_scale == 0) return false;

    // Sim::GetTick: mov rax, [rcx]; ... mov ecx, [rax + off_sim_tick] (8b (48|88) disp)
    {
        const size_t n = std::min<size_t>(64, static_cast<size_t>(text.va + text.size - lua_gt));
        const uint8_t* b = text.PtrAt(lua_gt, n);
        for (size_t i = 0; i + 6 <= n; ++i) {
            if (b[i] == 0x8b) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(b + i + 1, n - (i + 1), 0x48, 0x88, disp, len) &&
                    IsSaneFieldOffset(disp, 4)) {
                    out_sim_tick = disp;
                    break;
                }
            }
        }
    }
    if (out_sim_tick == 0) return false;

    // 2. Sim::m_simAccum from "Simulation::luaUpdate" profiler anchor in Sim::Update
    static constexpr char kProfTag[] = "Simulation::luaUpdate";
    constexpr size_t kTagLen = sizeof(kProfTag) - 1;
    uint64_t tag_va = 0;
    if (rdata.size > kTagLen) {
        const size_t limit = rdata.size - (kTagLen + 1);
        for (size_t i = 0; i <= limit; ++i) {
            if (rdata.bytes[i] == 'S' && rdata.bytes[i + kTagLen] == 0 &&
                std::memcmp(rdata.bytes + i, kProfTag, kTagLen) == 0) {
                tag_va = rdata.va + static_cast<uint64_t>(i);
                break;
            }
        }
    }
    if (tag_va == 0) return false;

    size_t lea_hits = 0;
    size_t lea_off = 0;
    for (size_t i = 0; i + 7 <= text.size; ++i) {
        if ((text.bytes[i] == 0x48 || text.bytes[i] == 0x4c) &&
            text.bytes[i + 1] == 0x8d &&
            (text.bytes[i + 2] & 0xc7u) == 0x05u) {
            const int32_t rel = LoadI32(text.bytes + i + 3);
            const uint64_t target = static_cast<uint64_t>(
                static_cast<int64_t>(text.va + i + 7) + static_cast<int64_t>(rel));
            if (target == tag_va) {
                lea_off = i;
                ++lea_hits;
            }
        }
    }
    if (lea_hits != 1) return false;

    // Scan backwards from the profiler anchor so we match the nearest m_simAccum add+store pair.
    const size_t win_start = lea_off > 128 ? lea_off - 128 : 0;
    const uint8_t* win = text.bytes + win_start;
    const size_t win_len = lea_off - win_start;
    if (win_len < 16) return false;
    for (size_t i = win_len - 16; ; --i) {
        // addss xmm0, [reg + disp32] -> f3 0f 58 (0x80|reg) disp32
        if (win[i] == 0xf3 && win[i + 1] == 0x0f && win[i + 2] == 0x58 &&
            (win[i + 3] & 0xf8u) == 0x80u) {
            const uint8_t rm = win[i + 3] & 0x07u;
            if (rm != 4 && rm != 5) {
                const int32_t d1 = LoadI32(win + i + 4);
                if (d1 > 0 && IsSaneFieldOffset(static_cast<size_t>(d1), 4)) {
                    const size_t k_end = std::min<size_t>(win_len, i + 28);
                    for (size_t k = i + 8; k + 8 <= k_end; ++k) {
                        // movss [reg + disp32], xmm0 -> f3 0f 11 (0x80|reg) disp32
                        if (win[k] == 0xf3 && win[k + 1] == 0x0f && win[k + 2] == 0x11 &&
                            win[k + 3] == static_cast<uint8_t>(0x80u | rm)) {
                            const int32_t d2 = LoadI32(win + k + 4);
                            if (d1 == d2) {
                                out_sim_accum = static_cast<size_t>(d1);
                                return true;
                            }
                        }
                    }
                }
            }
        }
        if (i == 0) break;
    }

    return false;
}

inline bool ParseSimDtorThunk(const SectionView& text,
                              uint64_t thunk_va,
                              intptr_t& out_adj,
                              uint64_t& out_target_va) {
    out_adj = 0;
    out_target_va = 0;
    const uint8_t* tb = text.PtrAt(thunk_va, 12);
    if (!tb) return false;

    // sub rcx, imm8; jmp rel32   (48 83 e9 <imm8> e9 <rel32>)
    if (tb[0] == 0x48 && tb[1] == 0x83 && tb[2] == 0xe9 && tb[4] == 0xe9) {
        const int32_t rel = LoadI32(tb + 5);
        out_adj = static_cast<intptr_t>(tb[3]);
        out_target_va = static_cast<uint64_t>(static_cast<int64_t>(thunk_va + 9) + rel);
        return out_adj > 0 && text.Contains(out_target_va, 4);
    }
    // sub rcx, imm8; jmp rel8    (48 83 e9 <imm8> eb <rel8>)
    if (tb[0] == 0x48 && tb[1] == 0x83 && tb[2] == 0xe9 && tb[4] == 0xeb) {
        const int8_t rel = static_cast<int8_t>(tb[5]);
        out_adj = static_cast<intptr_t>(tb[3]);
        out_target_va = static_cast<uint64_t>(static_cast<int64_t>(thunk_va + 6) + rel);
        return out_adj > 0 && text.Contains(out_target_va, 4);
    }
    // sub rcx, imm32; jmp rel32  (48 81 e9 <imm32> e9 <rel32>)
    if (tb[0] == 0x48 && tb[1] == 0x81 && tb[2] == 0xe9 && tb[7] == 0xe9) {
        const int32_t imm = LoadI32(tb + 3);
        const int32_t rel = LoadI32(tb + 8);
        if (imm <= 0 || imm > 0x1000) return false;
        out_adj = static_cast<intptr_t>(imm);
        out_target_va = static_cast<uint64_t>(static_cast<int64_t>(thunk_va + 12) + rel);
        return text.Contains(out_target_va, 4);
    }
    return false;
}

} // namespace win64_detail

// Resolves all Win64 vtable hook slots and struct member offsets dynamically from
// wildcarded code signatures, Lua method tables, and profiler string anchors, with
// multi-source cross-validation.
inline bool ResolveWin64Layout(const SectionView& text,
                               const SectionView& rdata,
                               const SectionView& data,
                               Win64ResolvedLayout& out) {
    using namespace win64_detail;
    out = {};

    if (!text.Valid() || !rdata.Valid() || !data.Valid()) {
        out.error = "Invalid PE section views (.text/.rdata/.data)";
        return false;
    }

    // -------------------------------------------------------------------------
    // 1. Lua method table offset extraction (AnimState + Entity)
    // -------------------------------------------------------------------------
    if (!ExtractAnimStateLuaOffsets(text, rdata, data, out.offsets,
                                    out.anim_duration_layout_checked, out.error)) {
        return false;
    }

    size_t entity_is_paused_lua = 0;
    size_t entity_sim_lua = 0;
    if (!ExtractEntityLuaOffsets(text, rdata, data, entity_is_paused_lua, entity_sim_lua, out.error)) {
        return false;
    }
    out.offsets.entity_is_paused = entity_is_paused_lua;
    out.offsets.entity_sim = entity_sim_lua;

    // -------------------------------------------------------------------------
    // 2. Wildcarded AnimRenderNode::Render -> fn_render + RenderNode offsets
    // -------------------------------------------------------------------------
    static const uint8_t kSigRenderBytes[] = {
        0x40, 0x53, 0x57, 0x41, 0x56, 0x48, 0x81, 0xec, 0x00, 0x00, 0x00, 0x00, // sub rsp, imm32
        0x48, 0x8b, 0xd9, 0x48, 0x8b, 0x8a, 0x00, 0x00, 0x00, 0x00,             // mov rcx, [rdx+ctx_off]
        0x48, 0x8b, 0xfa, 0x48, 0x8b, 0x49, 0x00,                               // mov rcx, [rcx+disp8]
        0xe8, 0x00, 0x00, 0x00, 0x00,                                           // call rel32
        0x8b, 0x93, 0x00, 0x00, 0x00, 0x00,                                     // mov edx, [rbx+mode_off]
        0x48, 0x8b, 0x8b, 0x00, 0x00, 0x00, 0x00,                               // mov rcx, [rbx+anim_off]
        0xf3, 0x0f, 0x10, 0x93, 0x00, 0x00, 0x00, 0x00,                         // movss xmm2, [rbx+time_off]
        0xe8, 0x00, 0x00, 0x00, 0x00                                            // call rel32
    };
    static constexpr char kSigRenderMask[] =
        "xxxxxxxx????"
        "xxxxxx????"
        "xxxxxx?"
        "x????"
        "xx????"
        "xxx????"
        "xxxx????"
        "x????";
    static_assert(sizeof(kSigRenderMask) - 1 == sizeof(kSigRenderBytes), "Render mask mismatch");

    out.fn_render_va = FindUniquePatternVA(text, kSigRenderBytes, kSigRenderMask,
                                           sizeof(kSigRenderBytes), &out.render_matches);
    if (!out.fn_render_va) {
        out.error = "Wildcarded AnimRenderNode::Render signature scan failed";
        return false;
    }

    {
        const uint8_t* rb = text.PtrAt(out.fn_render_va, sizeof(kSigRenderBytes));
        const uint32_t off_mode = LoadU32(rb + 36);
        const uint32_t off_anim = LoadU32(rb + 43);
        const uint32_t off_time = LoadU32(rb + 51);
        if (!IsSaneFieldOffset(off_mode, 4) ||
            !IsSaneFieldOffset(off_anim, 8) ||
            !IsSaneFieldOffset(off_time, 4)) {
            out.error = "Extracted AnimRenderNode offsets out of sane bounds";
            return false;
        }
        out.offsets.render_node_mode = off_mode;
        out.offsets.render_node_anim = off_anim;
        out.offsets.render_node_time = off_time;
    }

    // -------------------------------------------------------------------------
    // 3. Wildcarded AnimInstance::QueueRender (all struct offsets & sizes masked)
    // -------------------------------------------------------------------------
    static const uint8_t kSigQueueRenderBytes[] = {
        0x48, 0x89, 0x6c, 0x24, 0x00, 0x48, 0x89, 0x74, 0x24, 0x00, 0x57, 0x48, 0x83, 0xec, 0x00,
        0xf6, 0x81, 0x00, 0x00, 0x00, 0x00, 0x01,
        0x49, 0x8b, 0xf8, 0x48, 0x8b, 0xea, 0x48, 0x8b, 0xf1,
        0x0f, 0x85, 0x00, 0x00, 0x00, 0x00,
        0x48, 0x83, 0xb9, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x84, 0x00, 0x00, 0x00, 0x00,
        0x48, 0x83, 0xb9, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x84, 0x00, 0x00, 0x00, 0x00,
        0xb9, 0x00, 0x00, 0x00, 0x00,
        0x48, 0x89, 0x5c, 0x24, 0x00,
        0xe8, 0x00, 0x00, 0x00, 0x00
    };
    static constexpr char kSigQueueRenderMask[] =
        "xxxx?xxxx?xxxx?"
        "xx????x"
        "xxxxxxxxx"
        "xx????"
        "xxx????xxx????"
        "xxx????xxx????"
        "x????"
        "xxxx?"
        "x????";
    static_assert(sizeof(kSigQueueRenderMask) - 1 == sizeof(kSigQueueRenderBytes), "QueueRender mask mismatch");

    out.fn_queue_render_va = FindUniquePatternVA(text, kSigQueueRenderBytes, kSigQueueRenderMask,
                                                 sizeof(kSigQueueRenderBytes), &out.queue_matches);
    if (!out.fn_queue_render_va) {
        out.error = "Wildcarded AnimInstance::QueueRender signature scan failed";
        return false;
    }

    // -------------------------------------------------------------------------
    // 4. Padding-free, offset-agnostic AnimState::Update thunk + UpdateImpl
    // -------------------------------------------------------------------------
    static const uint8_t kSigUpdateThunk2Disp32[] = {
        0x80, 0xb9, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x41, 0x0f, 0x94, 0xc0,
        0xe9, 0x00, 0x00, 0x00, 0x00
    };
    static constexpr char kSigUpdateThunk2Disp32Mask[] = "xx????xxxxxx????";
    static_assert(sizeof(kSigUpdateThunk2Disp32Mask) - 1 == sizeof(kSigUpdateThunk2Disp32), "Thunk2 disp32 mismatch");

    static const uint8_t kSigUpdateThunk2Disp8[] = {
        0x80, 0x79, 0x00, 0x00,
        0x41, 0x0f, 0x94, 0xc0,
        0xe9, 0x00, 0x00, 0x00, 0x00
    };
    static constexpr char kSigUpdateThunk2Disp8Mask[] = "xx?xxxxxx????";
    static_assert(sizeof(kSigUpdateThunk2Disp8Mask) - 1 == sizeof(kSigUpdateThunk2Disp8), "Thunk2 disp8 mismatch");

    uint64_t thunk2_va = FindUniquePatternVA(text, kSigUpdateThunk2Disp32, kSigUpdateThunk2Disp32Mask,
                                             sizeof(kSigUpdateThunk2Disp32), &out.update_matches);
    size_t awp_from_thunk = 0;
    if (thunk2_va) {
        const uint8_t* tb = text.PtrAt(thunk2_va, sizeof(kSigUpdateThunk2Disp32));
        awp_from_thunk = static_cast<size_t>(LoadU32(tb + 2));
        const int32_t rel = LoadI32(tb + 12);
        out.fn_update_impl_va = static_cast<uint64_t>(
            static_cast<int64_t>(thunk2_va + sizeof(kSigUpdateThunk2Disp32)) + rel);
    } else {
        thunk2_va = FindUniquePatternVA(text, kSigUpdateThunk2Disp8, kSigUpdateThunk2Disp8Mask,
                                        sizeof(kSigUpdateThunk2Disp8), &out.update_matches);
        if (thunk2_va) {
            const uint8_t* tb = text.PtrAt(thunk2_va, sizeof(kSigUpdateThunk2Disp8));
            awp_from_thunk = static_cast<size_t>(tb[2]);
            const int32_t rel = LoadI32(tb + 9);
            out.fn_update_impl_va = static_cast<uint64_t>(
                static_cast<int64_t>(thunk2_va + sizeof(kSigUpdateThunk2Disp8)) + rel);
        }
    }

    if (!thunk2_va || !text.Contains(out.fn_update_impl_va, 64)) {
        out.error = "AnimState::Update thunk signature scan failed";
        return false;
    }

    if (awp_from_thunk != out.offsets.anim_state_animate_while_paused) {
        out.error = "Cross-validation failed: AnimateWhilePaused thunk offset != Lua offset";
        return false;
    }

    // Locate the first Update thunk (`xor r8d, r8d; jmp UpdateImpl`) immediately preceding thunk2
    // without assuming a fixed number of 0xCC alignment padding bytes.
    {
        const uint64_t search_start = thunk2_va > text.va + 48 ? thunk2_va - 48 : text.va;
        for (uint64_t cand = thunk2_va - 8; cand >= search_start; --cand) {
            const uint8_t* b = text.PtrAt(cand, 8);
            if (b && b[0] == 0x45 && b[1] == 0x33 && b[2] == 0xc0 && b[3] == 0xe9) {
                const int32_t rel = LoadI32(b + 4);
                const uint64_t target = static_cast<uint64_t>(static_cast<int64_t>(cand + 8) + rel);
                if (target == out.fn_update_impl_va) {
                    out.fn_update_va = cand;
                    break;
                }
            }
            if (cand == search_start) break;
        }
    }
    if (!out.fn_update_va) {
        out.error = "Failed to locate primary AnimState::Update thunk preceding UpdateWhilePaused";
        return false;
    }

    // Extract & cross-validate offsets inside AnimState::UpdateImpl:
    //   - AnimState::m_paused (cross-check == Lua Pause)
    //   - AnimState::m_entity (extracted)
    //   - Entity::m_isPaused  (cross-check == Lua Entity::IsAwake)
    //   - AnimInstance::m_time (extracted right after movss [rbx+cur_time], xmm0)
    {
        const size_t scan_len = std::min<size_t>(512, static_cast<size_t>(text.va + text.size - out.fn_update_impl_va));
        const uint8_t* ub = text.PtrAt(out.fn_update_impl_va, scan_len);

        bool paused_ok = false;
        bool entity_and_ent_paused_ok = false;
        size_t paused_pos = 0;

        for (size_t i = 0; i + 8 <= std::min<size_t>(scan_len, 96); ++i) {
            // cmp byte ptr [rcx + disp], 0 -> 80 (79|b9) disp 00
            if (ub[i] == 0x80) {
                size_t disp = 0, len = 0;
                if (ReadModRMDisp(ub + i + 1, scan_len - (i + 1), 0x79, 0xb9, disp, len) &&
                    i + 1 + len < scan_len && ub[i + 1 + len] == 0x00) {
                    if (disp != out.offsets.anim_state_paused) {
                        out.error = "Cross-validation failed: UpdateImpl m_paused != Lua Pause";
                        return false;
                    }
                    paused_ok = true;
                    paused_pos = i + 2 + len;
                    break;
                }
            }
        }
        if (!paused_ok) {
            out.error = "Failed to verify AnimState::m_paused in UpdateImpl";
            return false;
        }

        const size_t ent_end = std::min<size_t>(scan_len, paused_pos + 64);
        for (size_t i = paused_pos; i + 10 <= ent_end; ++i) {
            // mov rax, [rcx + off_entity] -> 48 8b (41|81) disp
            if (ub[i] == 0x48 && ub[i + 1] == 0x8b) {
                size_t ent_disp = 0, ent_len = 0;
                if (!ReadModRMDisp(ub + i + 2, scan_len - (i + 2), 0x41, 0x81, ent_disp, ent_len)) {
                    continue;
                }
                const size_t next = i + 2 + ent_len;
                // Immediately followed by cmp byte ptr [rax + off_ent_paused], 0 -> 80 (78|b8) disp 00
                if (next + 4 <= scan_len && ub[next] == 0x80) {
                    size_t ep_disp = 0, ep_len = 0;
                    if (ReadModRMDisp(ub + next + 1, scan_len - (next + 1), 0x78, 0xb8, ep_disp, ep_len) &&
                        next + 1 + ep_len < scan_len && ub[next + 1 + ep_len] == 0x00) {
                        if (ep_disp != out.offsets.entity_is_paused) {
                            out.error = "Cross-validation failed: UpdateImpl Entity::m_isPaused != Lua IsAwake";
                            return false;
                        }
                        if (!IsSaneFieldOffset(ent_disp, 8)) {
                            out.error = "Extracted AnimState::m_entity offset out of sane bounds";
                            return false;
                        }
                        out.offsets.anim_state_entity = ent_disp;
                        entity_and_ent_paused_ok = true;
                        break;
                    }
                }
            }
        }
        if (!entity_and_ent_paused_ok) {
            out.error = "Failed to extract AnimState::m_entity / verify Entity::m_isPaused in UpdateImpl";
            return false;
        }

        // Find `movss [rbx + off_cur_time], xmm0` immediately followed by `movss [anim_inst_reg + off_inst_time], xmm0`
        bool got_inst_time = false;
        for (size_t i = paused_pos; i + 12 <= scan_len; ++i) {
            if (ub[i] == 0xf3 && ub[i + 1] == 0x0f && ub[i + 2] == 0x11) {
                size_t ct_disp = 0, ct_len = 0;
                if (!ReadModRMDisp(ub + i + 3, scan_len - (i + 3), 0x43, 0x83, ct_disp, ct_len)) {
                    continue;
                }
                if (ct_disp != out.offsets.anim_state_cur_time) {
                    continue;
                }
                const size_t next = i + 3 + ct_len;
                if (next + 5 <= scan_len && ub[next] == 0xf3 && ub[next + 1] == 0x0f && ub[next + 2] == 0x11) {
                    const uint8_t modrm = ub[next + 3];
                    const uint8_t mod = (modrm >> 6) & 0x03u;
                    const uint8_t reg = (modrm >> 3) & 0x07u; // must be xmm0 (0)
                    const uint8_t rm = modrm & 0x07u;
                    if (reg == 0 && rm != 3 && rm != 4 && rm != 5) {
                        size_t it_disp = 0;
                        if (mod == 1 && next + 5 <= scan_len) {
                            const int8_t d = static_cast<int8_t>(ub[next + 4]);
                            if (d > 0) it_disp = static_cast<size_t>(d);
                        } else if (mod == 2 && next + 8 <= scan_len) {
                            const int32_t d = LoadI32(ub + next + 4);
                            if (d > 0) it_disp = static_cast<size_t>(d);
                        }
                        if (IsSaneFieldOffset(it_disp, 4)) {
                            out.offsets.anim_inst_time = it_disp;
                            got_inst_time = true;
                            break;
                        }
                    }
                }
            }
        }
        if (!got_inst_time) {
            out.error = "Failed to extract AnimInstance::m_time from UpdateImpl";
            return false;
        }
    }

    // -------------------------------------------------------------------------
    // 5. Locate .rdata vtable slots for Render, QueueRender, Update
    // -------------------------------------------------------------------------
    size_t slot_render_matches = 0;
    size_t slot_update_matches = 0;
    out.slot_render_va = FindUniquePointerSlotVA(rdata, out.fn_render_va, &slot_render_matches);
    out.slot_update_va = FindUniquePointerSlotVA(rdata, out.fn_update_va, &slot_update_matches);
    out.queue_slot_count = FindPointerSlotsVA(rdata, out.fn_queue_render_va, out.queue_slots_va, 4);

    if (!out.slot_render_va || !out.slot_update_va ||
        out.queue_slot_count < 1u || out.queue_slot_count > 2u) {
        out.error = "Vtable slot scan failed in .rdata";
        return false;
    }

    uint64_t render_dtor_va = 0;
    if (!rdata.ReadU64(out.slot_render_va + 8, render_dtor_va) || !text.Contains(render_dtor_va, 4)) {
        out.error = "Unexpected AnimRenderNode vtable layout (missing dtor at +1)";
        return false;
    }
    for (size_t i = 0; i < out.queue_slot_count; ++i) {
        uint64_t neighbor_va = 0;
        if (!rdata.ReadU64(out.queue_slots_va[i] + 8, neighbor_va) || !text.Contains(neighbor_va, 4)) {
            out.error = "Unexpected QueueRender vtable neighbor";
            return false;
        }
    }

    // Cross-check AnimRenderNode vtable against AnimRenderNode::ctor called from QueueRender
    {
        const size_t qn = std::min<size_t>(128, static_cast<size_t>(text.va + text.size - out.fn_queue_render_va));
        const uint8_t* qb = text.PtrAt(out.fn_queue_render_va, qn);
        if (qb && qn > sizeof(kSigQueueRenderBytes) + 20) {
            // Find the next `call rel32` after the allocation call at the end of kSigQueueRenderBytes
            for (size_t i = sizeof(kSigQueueRenderBytes); i + 5 <= qn; ++i) {
                if (qb[i] == 0xe8) {
                    const int32_t rel = LoadI32(qb + i + 1);
                    const uint64_t ctor_va = static_cast<uint64_t>(
                        static_cast<int64_t>(out.fn_queue_render_va + i + 5) + rel);
                    if (text.Contains(ctor_va, 96)) {
                        const uint8_t* cb = text.PtrAt(ctor_va, 96);
                        for (size_t k = 0; k + 7 <= 96; ++k) {
                            if (cb[k] == 0x48 && cb[k + 1] == 0x8d && cb[k + 2] == 0x05) {
                                const int32_t vrel = LoadI32(cb + k + 3);
                                const uint64_t vtable_va = static_cast<uint64_t>(
                                    static_cast<int64_t>(ctor_va + k + 7) + vrel);
                                if (vtable_va == out.slot_render_va) {
                                    out.render_ctor_vtable_matched = true;
                                    break;
                                }
                            }
                        }
                    }
                    break;
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 6. Optional Sim::~Sim vtable & m_simAccum / m_timeScale sync resolution
    //    (gracefully falls back to wall-clock SubtickClock if any piece fails)
    // -------------------------------------------------------------------------
    size_t sim_ts = 0;
    size_t sim_tick = 0;
    size_t sim_accum = 0;
    if (out.offsets.entity_sim != 0 && ExtractSimOffsets(text, rdata, data, sim_ts, sim_tick, sim_accum)) {
        static const uint8_t kSigSimV30Bytes[] = {
            0x48, 0x89, 0x5c, 0x24, 0x00, 0x48, 0x89, 0x74, 0x24, 0x00, 0x57, 0x48, 0x83, 0xec, 0x00,
            0x48, 0x8b, 0xd9, 0x8b, 0x4a, 0x00, 0x83, 0xe9, 0x0a, 0x74, 0x00,
            0x83, 0xf9, 0x01, 0x0f, 0x85, 0x00, 0x00, 0x00, 0x00,
            0x83, 0x7b, 0x00, 0x00, 0x0f, 0x86, 0x00, 0x00, 0x00, 0x00,
            0xc7, 0x44, 0x24, 0x00, 0x0b, 0x00, 0x00, 0x00
        };
        static constexpr char kSigSimV30Mask[] =
            "xxxx?xxxx?xxxx?"
            "xxxxx?xxxx?"
            "xxxxx????"
            "xx?xxx????"
            "xxx?xxxx";
        static_assert(sizeof(kSigSimV30Mask) - 1 == sizeof(kSigSimV30Bytes), "SimV30 mask mismatch");

        out.fn_sim_v30_va = FindUniquePatternVA(text, kSigSimV30Bytes, kSigSimV30Mask,
                                                sizeof(kSigSimV30Bytes), &out.sim_v30_matches);
        uint64_t sim_v30_slots[4] = {};
        const size_t sim_slot_count = out.fn_sim_v30_va
            ? FindPointerSlotsVA(rdata, out.fn_sim_v30_va, sim_v30_slots, 4)
            : 0u;

        bool sim_vtable_ok = (out.fn_sim_v30_va != 0 && sim_slot_count >= 1u && sim_slot_count <= 2u);
        for (size_t i = 0; sim_vtable_ok && i < sim_slot_count; ++i) {
            const uint64_t slot_va = sim_v30_slots[i];
            uint64_t thunk_fn = 0;
            uint64_t slot_p1 = 0;
            uint64_t slot_p2 = 0;
            if (!rdata.ReadU64(slot_va - 8, thunk_fn) ||
                !rdata.ReadU64(slot_va + 8, slot_p1) ||
                !rdata.ReadU64(slot_va + 16, slot_p2)) {
                sim_vtable_ok = false;
                break;
            }
            intptr_t adj = 0;
            uint64_t target_primary = 0;
            if (!ParseSimDtorThunk(text, thunk_fn, adj, target_primary)) {
                sim_vtable_ok = false;
                break;
            }
            uint64_t primary_slot_va = 0;
            if (slot_p1 == target_primary) {
                primary_slot_va = slot_va + 8;
            } else if (slot_p1 == 0 && slot_p2 == target_primary) {
                primary_slot_va = slot_va + 16;
            } else {
                sim_vtable_ok = false;
                break;
            }
            out.sim_thunk_slots_va[i] = slot_va - 8;
            out.sim_primary_slots_va[i] = primary_slot_va;
            out.sim_thunk_adj[i] = adj;
        }

        if (sim_vtable_ok) {
            out.offsets.sim_time_scale = sim_ts;
            out.offsets.sim_tick = sim_tick;
            out.offsets.sim_accum = sim_accum;
            out.sim_slot_count = sim_slot_count;
            out.sim_sync_ok = true;
        }
    }

    return true;
}

} // namespace dst::anim_interp
