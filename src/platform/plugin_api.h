#pragma once

#include <cstddef>
#include <cstdint>

#ifdef _WIN32
    #define DST_PLUGIN_EXPORT extern "C" __declspec(dllexport)
    #define DST_PLUGIN_CALL __cdecl
#else
    #define DST_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
    #define DST_PLUGIN_CALL
#endif

constexpr uint32_t DST_PLUGIN_ABI_VERSION = 2u;

struct DstHostApi {
    uint32_t abi_version;
    void (DST_PLUGIN_CALL *log_line)(const char* msg);
    size_t (DST_PLUGIN_CALL *get_data_file_path)(const char* filename, char* out_buf, size_t out_cap);
    size_t (DST_PLUGIN_CALL *get_env)(const char* name, char* out_buf, size_t out_cap);
    int (DST_PLUGIN_CALL *read_anim_interp_setting)(int* out_enabled);
};

using PFN_dst_plugin_init = int (DST_PLUGIN_CALL *)(const DstHostApi* host);
using PFN_dst_plugin_on_end_of_frame = void (DST_PLUGIN_CALL *)(void);
