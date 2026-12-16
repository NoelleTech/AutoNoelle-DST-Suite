#include "../binary_hook.h"

#include <cstring>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>

namespace dst::binary_hook {

namespace {

bool FindMachO64Segment(const char* seg_name, const segment_command_64** out_seg, intptr_t* out_slide) {
    const mach_header* mh = _dyld_get_image_header(0);
    if (!mh || mh->magic != MH_MAGIC_64) return false;
    const auto* hdr = reinterpret_cast<const mach_header_64*>(mh);
    const intptr_t slide = _dyld_get_image_vmaddr_slide(0);

    const uint8_t* cursor = reinterpret_cast<const uint8_t*>(hdr + 1);
    for (uint32_t i = 0; i < hdr->ncmds; ++i) {
        const auto* lc = reinterpret_cast<const load_command*>(cursor);
        if (lc->cmd == LC_SEGMENT_64) {
            const auto* seg = reinterpret_cast<const segment_command_64*>(lc);
            if (std::strncmp(seg->segname, seg_name, sizeof(seg->segname)) == 0) {
                *out_seg = seg;
                *out_slide = slide;
                return true;
            }
        }
        cursor += lc->cmdsize;
    }
    return false;
}

} // namespace

bool GetMainTextSection(ImageSection& out) {
    out = {};
    const segment_command_64* seg = nullptr;
    intptr_t slide = 0;
    if (!FindMachO64Segment("__TEXT", &seg, &slide)) return false;

    const auto* sects = reinterpret_cast<const section_64*>(seg + 1);
    for (uint32_t i = 0; i < seg->nsects; ++i) {
        if (std::strncmp(sects[i].sectname, "__text", sizeof(sects[i].sectname)) == 0) {
            out.base = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(sects[i].addr + slide));
            out.size = static_cast<size_t>(sects[i].size);
            return out.base != nullptr && out.size > 0;
        }
    }
    return false;
}

bool GetMainVtableSection(ImageSection& out) {
    out = {};
    const segment_command_64* seg = nullptr;
    intptr_t slide = 0;
    if (!FindMachO64Segment("__DATA", &seg, &slide)) return false;

    out.base = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(seg->vmaddr + slide));
    out.size = static_cast<size_t>(seg->vmsize);
    return out.base != nullptr && out.size > 0;
}

bool GetMainDataSection(ImageSection& out) {
    return GetMainVtableSection(out);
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
    if (out_original) {
        *out_original = *slot;
    }
    __atomic_store_n(slot, replacement, __ATOMIC_RELEASE);
    return true;
}

} // namespace dst::binary_hook
