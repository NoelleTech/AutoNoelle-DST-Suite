#pragma once

#include <atomic>
#include <string>

namespace dst::host {

#if defined(__GNUC__) || defined(__clang__)
#define DST_PRINTF_LIKE(fmt_idx, first_arg) __attribute__((format(printf, fmt_idx, first_arg)))
#else
#define DST_PRINTF_LIKE(fmt_idx, first_arg)
#endif

// Platform-specific Klei DST user data directory (e.g. ~/Documents/Klei/DoNotStarveTogether).
std::string GetDataDir();
std::string GetDataFilePath(const char* filename);

// Safe environment variable lookup (empty string when unset).
std::string GetEnv(const char* name);

// Thread-safe logger writing to <DataDir>/dst_batch_stats.log.
void LogMsg(const char* fmt, ...) DST_PRINTF_LIKE(1, 2);

// Unified configuration readers across <DataDir>/<userid>/client_save/dst_native_settings
// and <DataDir>/dst_*.txt (newest modification time wins).
bool ReadBatchModeSetting(std::string& out_mode);
bool ReadAnimInterpSetting(bool& out_enabled);
bool ReadFpsLimitSetting(int& out_fps);

// Writes KLEI PersistentString status JSON into <DataDir>/<userid>/client_save/dst_native_status
// so in-game UI can report live patch and sidecar status.
void WriteNativeStatus(const char* batch_mode,
                       bool anim_requested,
                       bool anim_loaded,
                       bool anim_failed,
                       const char* anim_reason,
                       int fps_limit = 0,
                       bool fps_active = false,
                       const char* fps_reason = "");

// Idempotent one-time initialization: runs PlatformInit() followed by dst::patches::OnInit().
extern std::atomic<bool> g_init_done;
void EnsureInit();
inline void EnsureInitFast() {
    if (!g_init_done.load(std::memory_order_acquire)) {
        EnsureInit();
    }
}

// Implemented by the active platform entry (platform/macos/entry_macos.mm or platform/win32/entry_win32.cpp).
void PlatformInit();

} // namespace dst::host
