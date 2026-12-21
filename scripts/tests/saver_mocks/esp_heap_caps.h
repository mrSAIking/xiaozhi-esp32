#pragma once
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <unordered_map>

constexpr int MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2, MALLOC_CAP_INTERNAL = 4;
inline bool fail_alloc=false;
inline size_t saver_allocated = 0, saver_peak = 0;
inline auto saver_allocations = std::unordered_map<void*, size_t>{};
inline void* heap_caps_aligned_alloc(size_t, size_t bytes, int caps) {
    assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (fail_alloc) return nullptr;
    auto* p = std::malloc(bytes);
    if (p) {
        saver_allocations.emplace(p, bytes);
        saver_allocated += bytes;
        saver_peak = std::max(saver_peak, saver_allocated);
    }
    return p;
}
inline void heap_caps_free(void* p) {
    saver_allocated -= saver_allocations.at(p);
    saver_allocations.erase(p);
    std::free(p);
}
inline size_t heap_caps_get_free_size(int) { return 8*1024*1024 - saver_allocated; }
inline size_t heap_caps_get_minimum_free_size(int caps) { return heap_caps_get_free_size(caps); }
inline size_t heap_caps_get_largest_free_block(int caps) { return heap_caps_get_free_size(caps); }
