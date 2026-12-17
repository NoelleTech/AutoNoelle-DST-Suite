#include "host.h"
#include "config_parse.h"
#include "../patch/registry.h"

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <vector>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <cwchar>
#else
    #include <dirent.h>
    #include <sys/stat.h>
#endif

namespace dst::host {

namespace {

std::once_flag g_init_once;
std::mutex g_log_mutex;
std::mutex g_status_mutex;
FILE* g_log_file = nullptr;

#if defined(_WIN32)
std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), &out[0], n);
    return out;
}

std::string WideToUtf8(const wchar_t* wide, int len = -1) {
    if (!wide || (len == 0) || (len < 0 && !*wide)) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide, len, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, len, &out[0], n, nullptr, nullptr);
    if (len < 0 && !out.empty() && out.back() == '\0') {
        out.pop_back();
    }
    return out;
}

std::FILE* OpenFileUtf8(const std::string& path, const wchar_t* wmode) {
    const std::wstring wpath = Utf8ToWide(path);
    if (wpath.empty()) return nullptr;
    return _wfopen(wpath.c_str(), wmode);
}

std::string ResolveWindowsDocumentsDirUtf8() {
    static std::once_flag docs_once;
    static std::string cached_docs;
    std::call_once(docs_once, []() {
        HMODULE shell32 = GetModuleHandleW(L"shell32.dll");
        if (!shell32) shell32 = LoadLibraryW(L"shell32.dll");
        if (shell32) {
            using PFN_SHGetKnownFolderPath = HRESULT (WINAPI*)(const GUID*, DWORD, HANDLE, PWSTR*);
            using PFN_CoTaskMemFree = void (WINAPI*)(LPVOID);
            auto pKnown = reinterpret_cast<PFN_SHGetKnownFolderPath>(
                reinterpret_cast<void*>(GetProcAddress(shell32, "SHGetKnownFolderPath")));
            HMODULE ole32 = GetModuleHandleW(L"ole32.dll");
            if (!ole32) ole32 = LoadLibraryW(L"ole32.dll");
            auto pFree = ole32 ? reinterpret_cast<PFN_CoTaskMemFree>(
                reinterpret_cast<void*>(GetProcAddress(ole32, "CoTaskMemFree"))) : nullptr;
            if (pKnown && pFree) {
                // FOLDERID_Documents = {FDD39AD0-238F-46AF-ADB4-6C85480369C7}
                static const GUID kFolderIdDocuments = {
                    0xFDD39AD0u, 0x238Fu, 0x46AFu,
                    {0xADu, 0xB4u, 0x6Cu, 0x85u, 0x48u, 0x03u, 0x69u, 0xC7u}
                };
                PWSTR wide_path = nullptr;
                if (SUCCEEDED(pKnown(&kFolderIdDocuments, 0, nullptr, &wide_path)) && wide_path) {
                    cached_docs = WideToUtf8(wide_path);
                    pFree(wide_path);
                }
            }
            if (cached_docs.empty()) {
                using PFN_SHGetFolderPathW = HRESULT (WINAPI*)(HWND, int, HANDLE, DWORD, LPWSTR);
                auto pFolder = reinterpret_cast<PFN_SHGetFolderPathW>(
                    reinterpret_cast<void*>(GetProcAddress(shell32, "SHGetFolderPathW")));
                if (pFolder) {
                    wchar_t buf[MAX_PATH * 2] = {};
                    constexpr int kCsidlPersonal = 0x0005;
                    if (SUCCEEDED(pFolder(nullptr, kCsidlPersonal, nullptr, 0, buf)) && buf[0] != L'\0') {
                        cached_docs = WideToUtf8(buf);
                    }
                }
            }
        }
    });
    return cached_docs;
}
#endif

std::string JoinPath(const std::string& dir, const std::string& child) {
    if (dir.empty()) return child;
    if (child.empty()) return dir;
#if defined(_WIN32)
    const char sep = '\\';
    if (dir.back() == '\\' || dir.back() == '/') return dir + child;
#else
    const char sep = '/';
    if (dir.back() == '/') return dir + child;
#endif
    return dir + sep + child;
}

bool IsDirectory(const std::string& path) {
    if (path.empty()) return false;
#if defined(_WIN32)
    const std::wstring wpath = Utf8ToWide(path);
    if (wpath.empty()) return false;
    const DWORD attrs = GetFileAttributesW(wpath.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);
#else
    struct stat st{};
    return (::stat(path.c_str(), &st) == 0) && S_ISDIR(st.st_mode);
#endif
}

bool GetFileMtimeSec(const std::string& path, int64_t& out_mtime) {
    if (path.empty()) return false;
#if defined(_WIN32)
    const std::wstring wpath = Utf8ToWide(path);
    if (wpath.empty()) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(wpath.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }
    const uint64_t ticks =
        (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
        static_cast<uint64_t>(fad.ftLastWriteTime.dwLowDateTime);
    constexpr uint64_t kEpochDiffTicks = 116444736000000000ULL;
    if (ticks < kEpochDiffTicks) {
        out_mtime = 0;
    } else {
        out_mtime = static_cast<int64_t>((ticks - kEpochDiffTicks) / 10000000ULL);
    }
    return true;
#else
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0 || S_ISDIR(st.st_mode)) {
        return false;
    }
    out_mtime = static_cast<int64_t>(st.st_mtime);
    return true;
#endif
}

std::vector<std::string> FindClientSaveDirs() {
    std::vector<std::string> dirs;
    const std::string data_dir = GetDataDir();
    if (data_dir.empty()) return dirs;

    const std::string direct = JoinPath(data_dir, "client_save");
    if (IsDirectory(direct)) {
        dirs.push_back(direct);
    }

#if defined(_WIN32)
    const std::wstring wpattern = Utf8ToWide(JoinPath(data_dir, "*"));
    WIN32_FIND_DATAW fd{};
    HANDLE h = wpattern.empty() ? INVALID_HANDLE_VALUE : FindFirstFileW(wpattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
            if (std::wcscmp(fd.cFileName, L".") == 0 || std::wcscmp(fd.cFileName, L"..") == 0) continue;
            const std::string child_utf8 = WideToUtf8(fd.cFileName);
            const std::string candidate = JoinPath(JoinPath(data_dir, child_utf8), "client_save");
            if (IsDirectory(candidate)) {
                dirs.push_back(candidate);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
#else
    DIR* d = ::opendir(data_dir.c_str());
    if (d) {
        while (struct dirent* ent = ::readdir(d)) {
            if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
            const std::string sub = JoinPath(data_dir, ent->d_name);
            if (!IsDirectory(sub)) continue;
            const std::string candidate = JoinPath(sub, "client_save");
            if (IsDirectory(candidate)) {
                dirs.push_back(candidate);
            }
        }
        ::closedir(d);
    }
#endif
    return dirs;
}

bool ReadFileText(const std::string& path, std::string& out, size_t max_bytes = 4096) {
    out.clear();
#if defined(_WIN32)
    std::FILE* f = OpenFileUtf8(path, L"rb");
#else
    std::FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;
    char buf[512];
    while (out.size() < max_bytes) {
        const size_t want = std::min(sizeof(buf), max_bytes - out.size());
        const size_t got = std::fread(buf, 1, want, f);
        if (got == 0) break;
        out.append(buf, got);
    }
    std::fclose(f);
    return !out.empty();
}

bool ReadNewestModSettings(dst::config::NativeSettingsData& out, int64_t& out_mtime) {
    bool found = false;
    int64_t best_mtime = -1;
    dst::config::NativeSettingsData best_data;

    for (const std::string& dir : FindClientSaveDirs()) {
        const std::string path = JoinPath(dir, "dst_native_settings");
        int64_t mtime = 0;
        if (!GetFileMtimeSec(path, mtime)) continue;
        std::string text;
        if (!ReadFileText(path, text)) continue;
        dst::config::NativeSettingsData parsed;
        if (!dst::config::ParseNativeSettingsJson(text, parsed)) continue;
        if (!found || mtime > best_mtime) {
            found = true;
            best_mtime = mtime;
            best_data = parsed;
        }
    }

    if (found) {
        out = best_data;
        out_mtime = best_mtime;
    }
    return found;
}

std::string SanitizeJsonToken(const char* raw, const char* fallback) {
    const char* s = (raw && *raw) ? raw : fallback;
    std::string out;
    if (!s) return out;
    for (; *s; ++s) {
        const unsigned char c = static_cast<unsigned char>(*s);
        if (c == '"' || c == '\\' || c < 0x20u) {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

} // namespace

std::string GetEnv(const char* name) {
    if (!name || !*name) return {};
#if defined(_WIN32)
    const std::wstring wname = Utf8ToWide(name);
    if (wname.empty()) return {};
    DWORD len = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
    if (len == 0) return {};
    std::wstring wout(len, L'\0');
    DWORD written = GetEnvironmentVariableW(wname.c_str(), &wout[0], len);
    if (written == 0) return {};
    wout.resize(written);
    return WideToUtf8(wout.data(), static_cast<int>(wout.size()));
#else
    const char* val = std::getenv(name);
    return val ? std::string(val) : std::string();
#endif
}

std::string GetDataDir() {
#if defined(_WIN32)
    std::string docs = ResolveWindowsDocumentsDirUtf8();
    if (!docs.empty()) {
        return JoinPath(docs, "Klei\\DoNotStarveTogether");
    }
    std::string profile = GetEnv("USERPROFILE");
    if (!profile.empty()) {
        return JoinPath(profile, "Documents\\Klei\\DoNotStarveTogether");
    }
    std::string tmp = GetEnv("TEMP");
    if (!tmp.empty()) return tmp;
    return ".";
#else
    std::string home = GetEnv("HOME");
    if (home.empty()) home = "/tmp";
    return home + "/Documents/Klei/DoNotStarveTogether";
#endif
}

std::string GetDataFilePath(const char* filename) {
    if (!filename) return GetDataDir();
#if defined(_WIN32)
    return GetDataDir() + "\\" + filename;
#else
    return GetDataDir() + "/" + filename;
#endif
}

void LogMsg(const char* fmt, ...) {
    std::lock_guard<std::mutex> lk(g_log_mutex);
    if (!g_log_file) {
#if defined(_WIN32)
        g_log_file = OpenFileUtf8(GetDataFilePath("dst_batch_stats.log"), L"w");
#else
        g_log_file = std::fopen(GetDataFilePath("dst_batch_stats.log").c_str(), "w");
#endif
        if (!g_log_file) return;
    }
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(g_log_file, fmt, ap);
    va_end(ap);
    std::fputc('\n', g_log_file);
    std::fflush(g_log_file);
}

std::atomic<bool> g_init_done{false};

void EnsureInit() {
    std::call_once(g_init_once, []() {
        PlatformInit();
        dst::patches::OnInit();
        g_init_done.store(true, std::memory_order_release);
    });
}

bool ReadBatchModeSetting(std::string& out_mode) {
    dst::config::NativeSettingsData mod_data;
    int64_t mod_mtime = 0;
    const bool has_mod = ReadNewestModSettings(mod_data, mod_mtime) && mod_data.has_batch_mode;

    const std::string txt_path = GetDataFilePath("dst_batch_mode.txt");
    int64_t txt_mtime = 0;
    std::string txt_mode;
    std::string txt_raw;
    const bool has_txt =
        GetFileMtimeSec(txt_path, txt_mtime) &&
        ReadFileText(txt_path, txt_raw, 256) &&
        dst::config::ParseBatchModeToken(txt_raw, txt_mode);

    return dst::config::PickNewerSetting(
        has_mod, mod_mtime, mod_data.batch_mode,
        has_txt, txt_mtime, txt_mode,
        out_mode);
}

bool ReadAnimInterpSetting(bool& out_enabled) {
    dst::config::NativeSettingsData mod_data;
    int64_t mod_mtime = 0;
    const bool has_mod = ReadNewestModSettings(mod_data, mod_mtime) && mod_data.has_anim_interp;

    const std::string txt_path = GetDataFilePath("dst_anim_interp.txt");
    int64_t txt_mtime = 0;
    bool txt_val = false;
    std::string txt_raw;
    const bool has_txt =
        GetFileMtimeSec(txt_path, txt_mtime) &&
        ReadFileText(txt_path, txt_raw, 256) &&
        dst::config::ParseToggleString(txt_raw, txt_val);

    return dst::config::PickNewerSetting(
        has_mod, mod_mtime, mod_data.anim_interp,
        has_txt, txt_mtime, txt_val,
        out_enabled);
}

bool ReadFpsLimitSetting(int& out_fps) {
    dst::config::NativeSettingsData mod_data;
    int64_t mod_mtime = 0;
    const bool has_mod = ReadNewestModSettings(mod_data, mod_mtime) && mod_data.has_fps_limit;

    const std::string txt_path = GetDataFilePath("dst_fps_limit.txt");
    int64_t txt_mtime = 0;
    int txt_val = 0;
    std::string txt_raw;
    const bool has_txt =
        GetFileMtimeSec(txt_path, txt_mtime) &&
        ReadFileText(txt_path, txt_raw, 256) &&
        dst::config::ParseFpsLimitToken(txt_raw, txt_val);

    return dst::config::PickNewerSetting(
        has_mod, mod_mtime, mod_data.fps_limit,
        has_txt, txt_mtime, txt_val,
        out_fps);
}

void WriteNativeStatus(const char* batch_mode,
                       bool anim_requested,
                       bool anim_loaded,
                       bool anim_failed,
                       const char* anim_reason,
                       int fps_limit,
                       bool fps_active,
                       const char* fps_reason) {
    const std::vector<std::string> dirs = FindClientSaveDirs();
    if (dirs.empty()) return;

#if defined(_WIN32)
    constexpr const char* kPlatform = "windows";
#else
    constexpr const char* kPlatform = "macos";
#endif
    const std::string safe_mode = SanitizeJsonToken(batch_mode, "unknown");
    const std::string safe_reason = SanitizeJsonToken(anim_reason, "");
    const std::string safe_fps_reason = SanitizeJsonToken(fps_reason, "");
    const long long now_sec = static_cast<long long>(std::time(nullptr));

    char payload[768] = {};
    const int n = std::snprintf(
        payload, sizeof(payload),
        "KLEI     1 {\"abi\":1,\"ts\":%lld,\"platform\":\"%s\",\"batch_mode\":\"%s\","
        "\"anim_requested\":%s,\"anim_loaded\":%s,\"anim_failed\":%s,\"anim_reason\":\"%s\","
        "\"fps_limit\":%d,\"fps_active\":%s,\"fps_reason\":\"%s\"}",
        now_sec,
        kPlatform,
        safe_mode.c_str(),
        anim_requested ? "true" : "false",
        anim_loaded ? "true" : "false",
        anim_failed ? "true" : "false",
        safe_reason.c_str(),
        fps_limit,
        fps_active ? "true" : "false",
        safe_fps_reason.c_str());
    if (n <= 0) return;
    const size_t len = static_cast<size_t>(n) < sizeof(payload) ? static_cast<size_t>(n) : (sizeof(payload) - 1);

    std::lock_guard<std::mutex> lk(g_status_mutex);
    for (const std::string& dir : dirs) {
        const std::string path = JoinPath(dir, "dst_native_status");
#if defined(_WIN32)
        std::FILE* f = OpenFileUtf8(path, L"wb");
#else
        std::FILE* f = std::fopen(path.c_str(), "wb");
#endif
        if (!f) continue;
        std::fwrite(payload, 1, len, f);
        std::fclose(f);
    }
}

} // namespace dst::host
