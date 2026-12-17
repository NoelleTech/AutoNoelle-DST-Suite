#include "../binary_hook.h"

#ifndef NOMINMAX
    #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstring>

namespace dst::binary_hook {

namespace {

bool FindPESection(const char* name, ImageSection& out) {
    out = {};
    HMODULE mod = GetModuleHandleA(nullptr);
    if (!mod) return false;

    uint8_t* base = reinterpret_cast<uint8_t*>(mod);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const IMAGE_SECTION_HEADER* sect = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (std::strncmp(reinterpret_cast<const char*>(sect[i].Name), name, IMAGE_SIZEOF_SHORT_NAME) == 0) {
            out.base = base + sect[i].VirtualAddress;
            out.size = static_cast<size_t>(sect[i].Misc.VirtualSize);
            return out.base != nullptr && out.size > 0;
        }
    }
    return false;
}

} // namespace

bool GetMainTextSection(ImageSection& out) {
    return FindPESection(".text", out);
}

bool GetMainVtableSection(ImageSection& out) {
    return FindPESection(".rdata", out);
}

bool GetMainDataSection(ImageSection& out) {
    return FindPESection(".data", out);
}

void* FindUniquePattern(const ImageSection& sec, const BytePattern& pat, size_t* out_match_count) {
    if (out_match_count) *out_match_count = 0;
    if (!sec.base || !pat.bytes || !pat.mask || pat.length == 0 || sec.size < pat.length) {
        return nullptr;
    }

    size_t count = 0;
    uint8_t* found = nullptr;
    const size_t limit = sec.size - pat.length;
    for (size_t i = 0; i <= limit; ++i) {
        if (pat.mask[0] == 'x' && sec.base[i] != pat.bytes[0]) continue;
        bool match = true;
        for (size_t j = 1; j < pat.length; ++j) {
            if (pat.mask[j] == 'x' && sec.base[i + j] != pat.bytes[j]) {
                match = false;
                break;
            }
        }
        if (match) {
            found = sec.base + i;
            ++count;
        }
    }

    if (out_match_count) *out_match_count = count;
    return count == 1 ? found : nullptr;
}

size_t FindPointerSlots(const ImageSection& sec, void* target_fn, void*** out_slots, size_t max_slots) {
    if (!sec.base || !target_fn || sec.size < sizeof(void*)) {
        return 0;
    }

    const uintptr_t raw_start = reinterpret_cast<uintptr_t>(sec.base);
    const uintptr_t raw_end = raw_start + sec.size;
    const uintptr_t align_mask = sizeof(void*) - 1;
    const uintptr_t aligned = (raw_start + align_mask) & ~align_mask;

    size_t count = 0;
    for (uintptr_t addr = aligned; addr + sizeof(void*) <= raw_end; addr += sizeof(void*)) {
        void** slot = reinterpret_cast<void**>(addr);
        if (*slot == target_fn) {
            if (out_slots && count < max_slots) {
                out_slots[count] = slot;
            }
            ++count;
        }
    }
    return count;
}

void** FindUniquePointerSlot(const ImageSection& sec, void* target_fn, size_t* out_match_count) {
    void** slot = nullptr;
    const size_t count = FindPointerSlots(sec, target_fn, &slot, 1);
    if (out_match_count) *out_match_count = count;
    return count == 1 ? slot : nullptr;
}

bool PatchPointerSlot(void** slot, void* replacement, void** out_original) {
    if (!slot || !replacement) return false;
    DWORD old_prot = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_prot)) {
        return false;
    }
    void* prev = InterlockedExchangePointer(slot, replacement);
    if (out_original) {
        *out_original = prev;
    }
    DWORD dummy = 0;
    VirtualProtect(slot, sizeof(void*), old_prot, &dummy);
    return true;
}

} // namespace dst::binary_hook
