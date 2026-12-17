#pragma once

#ifdef _WIN32

#ifndef NOMINMAX
    #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dst::win32 {

inline bool EqualsIgnoreCaseAscii(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (std::tolower(static_cast<unsigned char>(*a)) !=
            std::tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

inline bool IsAddressInModule(HMODULE mod, const void* addr) {
    if (!mod || !addr) return false;
    const auto* base = reinterpret_cast<const uint8_t*>(mod);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    const uintptr_t start = reinterpret_cast<uintptr_t>(base);
    const uintptr_t end = start + nt->OptionalHeader.SizeOfImage;
    const uintptr_t p = reinterpret_cast<uintptr_t>(addr);
    return p >= start && p < end;
}

inline const char* ResolveExportNameByOrdinal(HMODULE export_mod, WORD ordinal) {
    if (!export_mod) return nullptr;
    const auto* base = reinterpret_cast<const uint8_t*>(export_mod);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;

    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) return nullptr;

    const auto* exp = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    if (ordinal < exp->Base) return nullptr;
    const DWORD target_func_idx = static_cast<DWORD>(ordinal) - exp->Base;
    if (target_func_idx >= exp->NumberOfFunctions) return nullptr;

    const auto* names = reinterpret_cast<const DWORD*>(base + exp->AddressOfNames);
    const auto* name_ordinals = reinterpret_cast<const WORD*>(base + exp->AddressOfNameOrdinals);
    for (DWORD i = 0; i < exp->NumberOfNames; ++i) {
        if (name_ordinals[i] == target_func_idx) {
            return reinterpret_cast<const char*>(base + names[i]);
        }
    }
    return nullptr;
}

inline bool WriteIatSlot(void** slot, void* new_val, void** out_old_val = nullptr) {
    if (!slot) return false;
    DWORD old_prot = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
        return false;
    }
    void* prev = InterlockedExchangePointer(slot, new_val);
    if (out_old_val) {
        *out_old_val = prev;
    }
    DWORD dummy = 0;
    VirtualProtect(slot, sizeof(void*), old_prot, &dummy);
    return true;
}

// Iterates all IAT entries of target_mod imported from import_dll_name_ci (or any DLL if nullptr).
// For ordinal imports, resolves the export name using ordinal_export_mod (if provided).
// Callback signature: void(const char* func_name, void** iat_slot)
template <typename Callback>
inline size_t ForEachIatEntry(HMODULE target_mod,
                              const char* import_dll_name_ci,
                              HMODULE ordinal_export_mod,
                              Callback&& cb) {
    if (!target_mod) return 0;
    const auto* base = reinterpret_cast<const uint8_t*>(target_mod);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;

    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) return 0;

    size_t visited = 0;
    const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; desc->Name != 0; ++desc) {
        const char* dll_name = reinterpret_cast<const char*>(base + desc->Name);
        if (import_dll_name_ci && !EqualsIgnoreCaseAscii(dll_name, import_dll_name_ci)) {
            continue;
        }
        const DWORD oft_rva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
        if (oft_rva == 0 || desc->FirstThunk == 0) continue;

        const auto* orig_thunk = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + oft_rva);
        auto* iat_thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(const_cast<uint8_t*>(base + desc->FirstThunk));

        for (; orig_thunk->u1.AddressOfData != 0; ++orig_thunk, ++iat_thunk) {
            const char* func_name = nullptr;
            if (IMAGE_SNAP_BY_ORDINAL(orig_thunk->u1.Ordinal)) {
                const WORD ord = static_cast<WORD>(IMAGE_ORDINAL(orig_thunk->u1.Ordinal));
                func_name = ResolveExportNameByOrdinal(ordinal_export_mod, ord);
            } else {
                const auto* ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(
                    base + orig_thunk->u1.AddressOfData);
                func_name = reinterpret_cast<const char*>(ibn->Name);
            }
            if (func_name && *func_name) {
                cb(func_name, reinterpret_cast<void**>(&iat_thunk->u1.Function));
                ++visited;
            }
        }
    }
    return visited;
}

inline bool PatchModuleIatByName(HMODULE target_mod,
                                 const char* import_dll_name_ci,
                                 const char* func_name,
                                 void* new_fn,
                                 void*** out_slot,
                                 void** out_orig) {
    if (!target_mod || !func_name || !new_fn) return false;
    bool patched = false;
    ForEachIatEntry(target_mod, import_dll_name_ci, nullptr, [&](const char* name, void** slot) {
        if (patched) return;
        if (std::strcmp(name, func_name) == 0) {
            void* prev = nullptr;
            if (WriteIatSlot(slot, new_fn, &prev)) {
                if (out_slot) *out_slot = slot;
                if (out_orig) *out_orig = prev;
                patched = true;
            }
        }
    });
    return patched;
}

} // namespace dst::win32

#endif // _WIN32
