#pragma once

#include <cstddef>
#include <cstdint>

namespace dst::binary_hook {

struct BytePattern {
    const uint8_t* bytes;
    const char* mask; // 'x' = exact match, '?' = wildcard
    size_t length;
};

struct ImageSection {
    uint8_t* base = nullptr;
    size_t size = 0;
};

bool GetMainTextSection(ImageSection& out);
bool GetMainVtableSection(ImageSection& out);
bool GetMainDataSection(ImageSection& out);

// Scans `sec` for `pat`. Returns the matched address only if match count == 1;
// otherwise returns nullptr.
void* FindUniquePattern(const ImageSection& sec, const BytePattern& pat, size_t* out_match_count = nullptr);

// Scans `sec` at pointer-aligned offsets for `target_fn`. Returns the slot address
// only if match count == 1; otherwise returns nullptr.
void** FindUniquePointerSlot(const ImageSection& sec, void* target_fn, size_t* out_match_count = nullptr);

// Scans `sec` at pointer-aligned offsets for `target_fn`, writing up to
// `max_slots` matching slot addresses into `out_slots` and returning the total match count.
size_t FindPointerSlots(const ImageSection& sec, void* target_fn, void*** out_slots, size_t max_slots);

// Atomically replaces `*slot` with `replacement`, saving the original value to
// `*out_original` when non-null.
bool PatchPointerSlot(void** slot, void* replacement, void** out_original);

} // namespace dst::binary_hook
