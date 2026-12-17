#include "sidecar_loader.h"
#include "config_parse.h"
#include "host.h"
#include "plugin_api.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#else
    #include <dlfcn.h>
#endif

namespace dst::sidecar {

namespace {

std::atomic<bool> g_loaded{false};
PFN_dst_plugin_on_end_of_frame g_on_eof = nullptr;
uint64_t g_frame_counter = 0;
bool g_last_requested = true;
bool g_load_failed_for_request = false;
const char* g_last_reason = "disabled_by_config";

#ifdef _WIN32
HMODULE g_sidecar_handle = nullptr;
#else
void* g_sidecar_handle = nullptr;
#endif

bool IsAnimInterpRequested() {
    bool requested = true;
    std::string env = dst::host::GetEnv("DST_ANIM_INTERP");
    if (!env.empty()) {
        dst::config::ParseToggleString(env, requested);
    }
    bool file_val = requested;
    if (dst::host::ReadAnimInterpSetting(file_val)) {
        requested = file_val;
    }
    return requested;
}

#ifdef _WIN32
std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int n = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), &out[0], n, nullptr, nullptr);
    return out;
}

std::wstring GetSelfDirW() {
    HMODULE self_mod = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&GetSelfDirW),
            &self_mod) || !self_mod) {
        return {};
    }
    wchar_t buf[4096] = {};
    DWORD len = GetModuleFileNameW(self_mod, buf, static_cast<DWORD>((sizeof(buf) / sizeof(buf[0])) - 1));
    if (len == 0 || len >= (sizeof(buf) / sizeof(buf[0]))) return {};
    std::wstring full(buf, len);
    size_t pos = full.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring() : full.substr(0, pos);
}

std::wstring GetExeDirW() {
    wchar_t buf[4096] = {};
    DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>((sizeof(buf) / sizeof(buf[0])) - 1));
    if (len == 0 || len >= (sizeof(buf) / sizeof(buf[0]))) return {};
    std::wstring full(buf, len);
    size_t pos = full.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring() : full.substr(0, pos);
}

std::wstring GetAnimInterpSidecarPathW() {
    const wchar_t* name = L"dst_anim_interp.dll";
    std::wstring dir = GetSelfDirW();
    std::wstring primary = dir.empty() ? std::wstring(name) : (dir + L"\\" + name);
    const DWORD attrs = GetFileAttributesW(primary.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return primary;
    }
    std::wstring exe_dir = GetExeDirW();
    if (!exe_dir.empty() && exe_dir != dir) {
        std::wstring fallback = exe_dir + L"\\" + name;
        const DWORD fb_attrs = GetFileAttributesW(fallback.c_str());
        if (fb_attrs != INVALID_FILE_ATTRIBUTES && (fb_attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            return fallback;
        }
    }
    return primary;
}
#else
std::string GetSelfDir() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&GetSelfDir), &info) == 0 || !info.dli_fname) {
        return {};
    }
    std::string full(info.dli_fname);
    size_t pos = full.find_last_of('/');
    return pos == std::string::npos ? std::string() : full.substr(0, pos);
}

std::string GetAnimInterpSidecarPath() {
    std::string dir = GetSelfDir();
    const char* name = "libdst_anim_interp.dylib";
    return dir.empty() ? std::string(name) : (dir + "/" + name);
}
#endif

size_t CopyStringToBuf(const std::string& src, char* out_buf, size_t out_cap) {
    if (out_buf && out_cap > 0) {
        const size_t n = src.size() < (out_cap - 1) ? src.size() : (out_cap - 1);
        if (n > 0) {
            std::memcpy(out_buf, src.data(), n);
        }
        out_buf[n] = '\0';
    }
    return src.size();
}

void DST_PLUGIN_CALL HostLogLine(const char* msg) {
    dst::host::LogMsg("%s", msg ? msg : "");
}

size_t DST_PLUGIN_CALL HostGetDataFilePath(const char* filename, char* out_buf, size_t out_cap) {
    return CopyStringToBuf(dst::host::GetDataFilePath(filename), out_buf, out_cap);
}

size_t DST_PLUGIN_CALL HostGetEnv(const char* name, char* out_buf, size_t out_cap) {
    return CopyStringToBuf(dst::host::GetEnv(name), out_buf, out_cap);
}

int DST_PLUGIN_CALL HostReadAnimInterpSetting(int* out_enabled) {
    bool val = false;
    if (!dst::host::ReadAnimInterpSetting(val)) {
        return 0;
    }
    if (out_enabled) {
        *out_enabled = val ? 1 : 0;
    }
    return 1;
}

bool TryLoadAnimInterp() {
    if (g_loaded.load(std::memory_order_acquire)) {
        g_last_reason = "ok";
        return true;
    }

#ifdef _WIN32
    const std::wstring wpath = GetAnimInterpSidecarPathW();
    const std::string path = WideToUtf8(wpath);
    const DWORD attrs = GetFileAttributesW(wpath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        g_last_reason = "sidecar_not_found";
        dst::host::LogMsg("[DSTHost] anim_interp enable failed: sidecar not found at %s", path.c_str());
        return false;
    }

    HMODULE mod = LoadLibraryW(wpath.c_str());
    if (!mod) {
        g_last_reason = "load_failed";
        dst::host::LogMsg("[DSTHost] anim_interp enable failed: LoadLibraryW(%s) error=%lu",
                          path.c_str(), static_cast<unsigned long>(GetLastError()));
        return false;
    }
    auto init_fn = reinterpret_cast<PFN_dst_plugin_init>(
        reinterpret_cast<void*>(GetProcAddress(mod, "dst_plugin_init")));
    auto eof_fn = reinterpret_cast<PFN_dst_plugin_on_end_of_frame>(
        reinterpret_cast<void*>(GetProcAddress(mod, "dst_plugin_on_end_of_frame")));
    if (!init_fn || !eof_fn) {
        g_last_reason = "missing_exports";
        dst::host::LogMsg("[DSTHost] anim_interp enable failed: missing plugin entry points in %s", path.c_str());
        FreeLibrary(mod);
        return false;
    }
#else
    const std::string path = GetAnimInterpSidecarPath();
    std::FILE* probe = std::fopen(path.c_str(), "rb");
    if (!probe) {
        g_last_reason = "sidecar_not_found";
        dst::host::LogMsg("[DSTHost] anim_interp enable failed: sidecar not found at %s", path.c_str());
        return false;
    }
    std::fclose(probe);

    void* mod = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod) {
        const char* err = dlerror();
        g_last_reason = "load_failed";
        dst::host::LogMsg("[DSTHost] anim_interp enable failed: dlopen(%s) failed: %s",
                          path.c_str(), err ? err : "unknown error");
        return false;
    }
    auto init_fn = reinterpret_cast<PFN_dst_plugin_init>(dlsym(mod, "dst_plugin_init"));
    auto eof_fn = reinterpret_cast<PFN_dst_plugin_on_end_of_frame>(dlsym(mod, "dst_plugin_on_end_of_frame"));
    if (!init_fn || !eof_fn) {
        g_last_reason = "missing_exports";
        dst::host::LogMsg("[DSTHost] anim_interp enable failed: missing plugin entry points in %s", path.c_str());
        dlclose(mod);
        return false;
    }
#endif

    DstHostApi host_api{};
    host_api.abi_version = DST_PLUGIN_ABI_VERSION;
    host_api.log_line = &HostLogLine;
    host_api.get_data_file_path = &HostGetDataFilePath;
    host_api.get_env = &HostGetEnv;
    host_api.read_anim_interp_setting = &HostReadAnimInterpSetting;

    const int ok = init_fn(&host_api);
    if (ok != 1) {
        g_last_reason = "init_failed";
        dst::host::LogMsg("[DSTHost] anim_interp enable failed: dst_plugin_init returned %d", ok);
#ifdef _WIN32
        FreeLibrary(mod);
#else
        dlclose(mod);
#endif
        return false;
    }

    g_sidecar_handle = mod;
    g_on_eof = eof_fn;
    g_last_reason = "ok";
    g_loaded.store(true, std::memory_order_release);
    dst::host::LogMsg("[DSTHost] Loaded anim_interp sidecar from %s", path.c_str());
    return true;
}

} // namespace

void Init() {
    g_last_requested = IsAnimInterpRequested();
    if (!g_last_requested) {
        g_last_reason = "disabled_by_config";
        dst::host::LogMsg("[DSTHost] anim_interp disabled by config; sidecar not loaded");
        return;
    }
    if (!TryLoadAnimInterp()) {
        g_load_failed_for_request = true;
    }
}

void OnEndOfFrame() {
    ++g_frame_counter;
    const bool loaded = g_loaded.load(std::memory_order_acquire);

    if (g_frame_counter % 30u == 0u) {
        bool requested = false;
        if (dst::host::ReadAnimInterpSetting(requested)) {
            g_last_requested = requested;
            if (loaded) {
                g_last_reason = requested ? "ok" : "disabled_by_config";
            } else if (requested) {
                if (!g_load_failed_for_request) {
                    if (!TryLoadAnimInterp()) {
                        g_load_failed_for_request = true;
                    }
                }
            } else {
                g_load_failed_for_request = false;
                g_last_reason = "disabled_by_config";
            }
        }
    }

    if (g_loaded.load(std::memory_order_acquire) && g_on_eof) {
        g_on_eof();
    }
}

bool IsAnimInterpLoaded() {
    return g_loaded.load(std::memory_order_acquire);
}

AnimInterpStatus GetAnimInterpStatus() {
    return {
        g_last_requested,
        g_loaded.load(std::memory_order_acquire),
        g_load_failed_for_request,
        g_last_reason
    };
}

} // namespace dst::sidecar
