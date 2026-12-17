#include "fps_unlock_patch.h"
#include "../../src/platform/config_parse.h"
#include "../../src/platform/host.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #define DST_FPS_UNLOCK_WIN64 1
#else
    #define DST_FPS_UNLOCK_WIN64 0
#endif

namespace dst::fps {

namespace {

constexpr int kDefaultFpsLimit = dst::config::kFpsLimitUnlimited; // 0 = Unlimited

std::atomic<int> g_fps_limit{kDefaultFpsLimit};
std::atomic<bool> g_active{false};
std::atomic<const char*> g_reason{"init"};
bool g_env_override = false;
uint64_t g_frame_count = 0;

int ReadConfiguredFpsLimit() {
    if (g_env_override) {
        return g_fps_limit.load(std::memory_order_relaxed);
    }
    int val = kDefaultFpsLimit;
    if (dst::host::ReadFpsLimitSetting(val)) {
        return val;
    }
    return kDefaultFpsLimit;
}

#if DST_FPS_UNLOCK_WIN64

struct Win64GameOffsets {
    bool scanned = false;
    bool found = false;
    uintptr_t mod_start = 0;
    uintptr_t mod_end = 0;
    uintptr_t text_start = 0;
    uintptr_t text_end = 0;
    void** services_ptr_slot = nullptr;
    uint32_t off_game_in_services = 0;
    uint32_t off_netbook_mode = 0;
    uint32_t off_target_ft = 0;
    uint32_t off_target_fps = 0;
    uint32_t off_subobj = 0;
    uint32_t off_subobj_vfunc = 0;
};

Win64GameOffsets g_win64;
void* g_last_game_ptr = nullptr;
int g_last_applied_fps = -999;

bool MatchPattern(const uint8_t* p, const int16_t* pat, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (pat[i] >= 0 && p[i] != static_cast<uint8_t>(pat[i])) {
            return false;
        }
    }
    return true;
}

bool LocateMainExecutableRanges(uintptr_t& mod_start, uintptr_t& mod_end,
                                uintptr_t& text_start, uintptr_t& text_end) {
    HMODULE exe = GetModuleHandleW(nullptr);
    if (!exe) return false;
    const auto* base = reinterpret_cast<const uint8_t*>(exe);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    mod_start = reinterpret_cast<uintptr_t>(base);
    mod_end = mod_start + nt->OptionalHeader.SizeOfImage;

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::memcmp(sec->Name, ".text", 5) == 0 && (sec->Name[5] == '\0')) {
            text_start = mod_start + sec->VirtualAddress;
            text_end = text_start + sec->Misc.VirtualSize;
            return text_end > text_start && text_end <= mod_end;
        }
    }
    return false;
}

bool ScanWin64Offsets() {
    if (g_win64.scanned) return g_win64.found;
    g_win64.scanned = true;

    if (!LocateMainExecutableRanges(
            g_win64.mod_start, g_win64.mod_end,
            g_win64.text_start, g_win64.text_end)) {
        g_reason.store("pe_scan_failed", std::memory_order_release);
        dst::host::LogMsg("FPS_UNLOCK: failed to locate main executable .text section");
        return false;
    }

    const auto* text = reinterpret_cast<const uint8_t*>(g_win64.text_start);
    const size_t text_len = g_win64.text_end - g_win64.text_start;

    // 1) Find g_GameServices store + SetGame(g_GameServices, cGame) call:
    //    48 8B D7                 mov rdx, rdi
    //    48 8B C8                 mov rcx, rax
    //    48 89 05 ?? ?? ?? ??     mov [rip + rel32], rax  -> &g_GameServices
    //    E8 ?? ?? ?? ??           call SetGame
    //    Verify SetGame begins with:
    //    48 8B 81 ?? ?? 00 00     mov rax, [rcx + offA]
    //    48 89 91 ?? ?? 00 00     mov [rcx + off_game], rdx
    //    48 89 50 08              mov [rax + 8], rdx
    static constexpr int16_t kSigServicesStore[] = {
        0x48, 0x8B, 0xD7,
        0x48, 0x8B, 0xC8,
        0x48, 0x89, 0x05, -1, -1, -1, -1,
        0xE8, -1, -1, -1, -1
    };
    static constexpr int16_t kSigSetGamePrologue[] = {
        0x48, 0x8B, 0x81, -1, -1, 0x00, 0x00,
        0x48, 0x89, 0x91, -1, -1, 0x00, 0x00,
        0x48, 0x89, 0x50, 0x08
    };

    void** services_slot = nullptr;
    uint32_t off_game = 0;
    for (size_t i = 0; i + sizeof(kSigServicesStore) / sizeof(kSigServicesStore[0]) <= text_len; ++i) {
        if (text[i] != 0x48 || text[i + 1] != 0x8B || text[i + 2] != 0xD7) continue;
        if (!MatchPattern(text + i, kSigServicesStore, sizeof(kSigServicesStore) / sizeof(kSigServicesStore[0]))) {
            continue;
        }
        int32_t call_rel = 0;
        std::memcpy(&call_rel, text + i + 14, sizeof(call_rel));
        const uintptr_t callee = g_win64.text_start + i + 18 + static_cast<intptr_t>(call_rel);
        if (callee < g_win64.text_start || callee + 18 > g_win64.text_end) continue;
        const auto* callee_p = reinterpret_cast<const uint8_t*>(callee);
        if (!MatchPattern(callee_p, kSigSetGamePrologue, sizeof(kSigSetGamePrologue) / sizeof(kSigSetGamePrologue[0]))) {
            continue;
        }

        int32_t global_rel = 0;
        std::memcpy(&global_rel, text + i + 9, sizeof(global_rel));
        const uintptr_t global_va = g_win64.text_start + i + 13 + static_cast<intptr_t>(global_rel);
        if (global_va < g_win64.mod_start || global_va + sizeof(void*) > g_win64.mod_end) continue;

        uint32_t disp = 0;
        std::memcpy(&disp, callee_p + 10, sizeof(disp));
        services_slot = reinterpret_cast<void**>(global_va);
        off_game = disp;
        break;
    }

    // 2) Find cGame::SetNetbookMode(bool) to extract exact cGame offsets:
    //    48 83 EC 28                 sub rsp, 28h
    //    88 91 [off_netbook:4]       mov [rcx + off_netbook], dl
    //    84 D2 74 0A                 test dl, dl; je +10
    //    F3 0F 10 05 [rel32]         movss xmm0, [1/30f]
    //    EB 08                       jmp +8
    //    F3 0F 10 05 [rel32]         movss xmm0, [1/60f]
    //    F3 0F 11 81 [off_ft:4]      movss [rcx + off_ft], xmm0
    //    84 D2 74 0A                 test dl, dl; je +10
    //    F3 0F 10 0D [rel32]         movss xmm1, [30.0f]
    //    EB 08                       jmp +8
    //    F3 0F 10 0D [rel32]         movss xmm1, [60.0f]
    //    F3 0F 11 89 [off_fps:4]     movss [rcx + off_fps], xmm1
    //    48 8B 49 [off_sub:1]        mov rcx, [rcx + off_sub]
    //    48 85 C9 74 06              test rcx, rcx; je +6
    //    48 8B 01                    mov rax, [rcx]
    //    FF 50 [off_vfunc:1]         call [rax + off_vfunc]
    static constexpr int16_t kSigSetNetbookMode[] = {
        0x48, 0x83, 0xEC, 0x28,
        0x88, 0x91, -1, -1, 0x00, 0x00,
        0x84, 0xD2, 0x74, 0x0A,
        0xF3, 0x0F, 0x10, 0x05, -1, -1, -1, -1,
        0xEB, 0x08,
        0xF3, 0x0F, 0x10, 0x05, -1, -1, -1, -1,
        0xF3, 0x0F, 0x11, 0x81, -1, -1, 0x00, 0x00,
        0x84, 0xD2, 0x74, 0x0A,
        0xF3, 0x0F, 0x10, 0x0D, -1, -1, -1, -1,
        0xEB, 0x08,
        0xF3, 0x0F, 0x10, 0x0D, -1, -1, -1, -1,
        0xF3, 0x0F, 0x11, 0x89, -1, -1, 0x00, 0x00,
        0x48, 0x8B, 0x49, -1,
        0x48, 0x85, 0xC9, 0x74, 0x06,
        0x48, 0x8B, 0x01,
        0xFF, 0x50, -1
    };

    bool found_netbook = false;
    uint32_t off_netbook = 0;
    uint32_t off_ft = 0;
    uint32_t off_fps = 0;
    uint32_t off_sub = 0;
    uint32_t off_vfunc = 0;
    constexpr size_t kNetbookLen = sizeof(kSigSetNetbookMode) / sizeof(kSigSetNetbookMode[0]);
    for (size_t i = 0; i + kNetbookLen <= text_len; ++i) {
        if (text[i] != 0x48 || text[i + 1] != 0x83 || text[i + 2] != 0xEC || text[i + 3] != 0x28) continue;
        if (!MatchPattern(text + i, kSigSetNetbookMode, kNetbookLen)) continue;
        std::memcpy(&off_netbook, text + i + 6, sizeof(off_netbook));
        std::memcpy(&off_ft, text + i + 36, sizeof(off_ft));
        std::memcpy(&off_fps, text + i + 66, sizeof(off_fps));
        off_sub = text[i + 73];
        off_vfunc = text[i + 84];
        found_netbook = true;
        break;
    }

    if (!services_slot || !found_netbook) {
        g_reason.store("sig_not_found", std::memory_order_release);
        dst::host::LogMsg(
            "FPS_UNLOCK: signature scan failed (services=%d, setnetbook=%d)",
            services_slot ? 1 : 0, found_netbook ? 1 : 0);
        return false;
    }

    g_win64.services_ptr_slot = services_slot;
    g_win64.off_game_in_services = off_game;
    g_win64.off_netbook_mode = off_netbook;
    g_win64.off_target_ft = off_ft;
    g_win64.off_target_fps = off_fps;
    g_win64.off_subobj = off_sub;
    g_win64.off_subobj_vfunc = off_vfunc;
    g_win64.found = true;

    dst::host::LogMsg(
        "FPS_UNLOCK: located Win64 game offsets (services_slot=%p, +0x%X, ft=+0x%X, fps=+0x%X, sub=+0x%X, vfunc=+0x%X)",
        reinterpret_cast<void*>(services_slot),
        off_game, off_ft, off_fps, off_sub, off_vfunc);
    return true;
}

void ApplyWin64FpsLimit(int fps_limit, bool force_subobj) {
    if (!ScanWin64Offsets()) {
        g_active.store(false, std::memory_order_release);
        return;
    }

    void* services = *g_win64.services_ptr_slot;
    if (!services) {
        g_active.store(false, std::memory_order_release);
        g_reason.store("waiting_game", std::memory_order_release);
        return;
    }

    void* game = *reinterpret_cast<void**>(
        reinterpret_cast<uint8_t*>(services) + g_win64.off_game_in_services);
    if (!game) {
        g_active.store(false, std::memory_order_release);
        g_reason.store("waiting_game", std::memory_order_release);
        return;
    }

    auto* game_bytes = reinterpret_cast<uint8_t*>(game);
    auto* ft_ptr = reinterpret_cast<float*>(game_bytes + g_win64.off_target_ft);
    auto* fps_ptr = reinterpret_cast<float*>(game_bytes + g_win64.off_target_fps);

    const float cur_ft = *ft_ptr;
    // Sanity guard on first attach: original targetFrameTime is 1/60 (~0.01667) or 1/30 (~0.03333)
    if (game != g_last_game_ptr) {
        if (!(cur_ft >= 0.0f && cur_ft <= 0.25f)) {
            g_active.store(false, std::memory_order_release);
            g_reason.store("invalid_game_state", std::memory_order_release);
            return;
        }
        g_last_game_ptr = game;
        force_subobj = true;
        dst::host::LogMsg(
            "FPS_UNLOCK: attached cGame=%p (orig ft=%.6f, orig fps=%.1f)",
            game, cur_ft, *fps_ptr);
    }

    // cGame::m_frame_time (+0x1D0) is read by Entity::EnableMovementPrediction as
    // (int)(ft * 1000.0f) and used as the integer divisor in HistoryBuffer (2100 / tick_ms).
    // Setting ft = 0.0f (or < 0.001f, i.e. > 1000 FPS) causes STATUS_INTEGER_DIVIDE_BY_ZERO
    // on networked / multi-shard worlds with movement prediction enabled.
    // Clamp effective target FPS to 500 FPS (ft >= 0.002f -> tick_ms >= 2) for both
    // VSync / Unlimited and explicit caps above 500.
    constexpr float kMaxSafeTargetFps = 500.0f;
    const float effective_fps =
        (fps_limit <= 0 || fps_limit > static_cast<int>(kMaxSafeTargetFps))
            ? kMaxSafeTargetFps
            : static_cast<float>(fps_limit);
    const float desired_ft = 1.0f / effective_fps;
    // Sub-object vfunc_58 computes (1.0f / targetFPS), so NEVER pass 0.0f (division by zero -> +inf hang).
    const float desired_fps = effective_fps;

    const bool ft_changed = std::fabs(cur_ft - desired_ft) > 1e-6f;
    const bool limit_changed = (fps_limit != g_last_applied_fps);

    if (ft_changed || limit_changed || force_subobj) {
        *ft_ptr = desired_ft;
        *fps_ptr = desired_fps;

        void* subobj = *reinterpret_cast<void**>(game_bytes + g_win64.off_subobj);
        if (subobj) {
            const uintptr_t vtbl = *reinterpret_cast<const uintptr_t*>(subobj);
            if (vtbl >= g_win64.mod_start && vtbl + g_win64.off_subobj_vfunc + sizeof(void*) <= g_win64.mod_end) {
                const uintptr_t fn_addr = *reinterpret_cast<const uintptr_t*>(vtbl + g_win64.off_subobj_vfunc);
                if (fn_addr >= g_win64.text_start && fn_addr < g_win64.text_end) {
                    using SetTargetFpsFn = void (*)(void*, float);
                    reinterpret_cast<SetTargetFpsFn>(fn_addr)(subobj, desired_fps);
                }
            }
        }

        if (limit_changed) {
            g_last_applied_fps = fps_limit;
            if (fps_limit == dst::config::kFpsLimitVsync) {
                dst::host::LogMsg(
                    "FPS_UNLOCK: applied limit=vsync (ft=%.6f, cap=%.0f FPS, swap_interval=1)",
                    desired_ft, desired_fps);
            } else if (fps_limit <= 0) {
                dst::host::LogMsg(
                    "FPS_UNLOCK: applied limit=unlimited (ft=%.6f, cap=%.0f FPS, swap_interval=0)",
                    desired_ft, desired_fps);
            } else {
                dst::host::LogMsg(
                    "FPS_UNLOCK: applied limit=%d FPS (effective=%.0f FPS, ft=%.6f, swap_interval=%d)",
                    fps_limit, desired_fps, desired_ft, (fps_limit > 60) ? 0 : -1);
            }
        }
    }

    g_active.store(true, std::memory_order_release);
    g_reason.store("ok", std::memory_order_release);
}

#endif // DST_FPS_UNLOCK_WIN64

} // namespace

void Init() {
    const std::string env_val = dst::host::GetEnv("DST_FPS_LIMIT");
    int parsed = kDefaultFpsLimit;
    if (!env_val.empty() && dst::config::ParseFpsLimitToken(env_val, parsed)) {
        g_env_override = true;
        g_fps_limit.store(parsed, std::memory_order_release);
        dst::host::LogMsg("FPS_UNLOCK: env override DST_FPS_LIMIT=%d", parsed);
    } else {
        g_env_override = false;
        const int cfg = ReadConfiguredFpsLimit();
        g_fps_limit.store(cfg, std::memory_order_release);
    }

#if DST_FPS_UNLOCK_WIN64
    ApplyWin64FpsLimit(g_fps_limit.load(std::memory_order_acquire), true);
#else
    g_active.store(false, std::memory_order_release);
    g_reason.store("unsupported_platform", std::memory_order_release);
#endif
}

void OnEndOfFrame() {
#if DST_FPS_UNLOCK_WIN64
    const uint64_t frame = ++g_frame_count;
    // Poll config at most once per second (checked every 60 frames); retry immediately while waiting for cGame*.
    const bool waiting = !g_active.load(std::memory_order_acquire);
    if (!waiting) {
        if (frame % 60u != 0u) {
            return;
        }
        static auto s_last_cfg_poll = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<double>(now - s_last_cfg_poll).count() < 1.0) {
            return;
        }
        s_last_cfg_poll = now;
    }

    const int desired = ReadConfiguredFpsLimit();
    const int prev = g_fps_limit.exchange(desired, std::memory_order_acq_rel);
    ApplyWin64FpsLimit(desired, desired != prev);
#else
    (void)g_frame_count;
#endif
}

int GetDesiredSwapInterval() {
    if (!g_active.load(std::memory_order_acquire)) {
        return -1;
    }
    const int limit = g_fps_limit.load(std::memory_order_acquire);
    if (limit == dst::config::kFpsLimitVsync) {
        return 1;
    }
    // Disable VSync when unlocked (0) or above 60 FPS so D3D9 VSync never caps or halves frame rate.
    if (limit == dst::config::kFpsLimitUnlimited || limit > 60) {
        return 0;
    }
    return -1;
}

FpsUnlockStatus GetStatus() {
    FpsUnlockStatus st{};
    st.limit = g_fps_limit.load(std::memory_order_acquire);
    st.active = g_active.load(std::memory_order_acquire);
    st.reason = g_reason.load(std::memory_order_acquire);
    return st;
}

} // namespace dst::fps
