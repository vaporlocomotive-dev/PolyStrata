#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace strata::poly {

inline size_t read_ahead_saturating_add(size_t a, size_t b) {
    return std::numeric_limits<size_t>::max() - a < b ? std::numeric_limits<size_t>::max() : a + b;
}

// Conservative lower bound on file-mapped (shareable) bytes already resident in the process working set on Windows.
// WorkingSetSize includes both private and shareable pages; PrivateUsage bounds private commit, so any excess
// (WorkingSetSize - PrivateUsage) is guaranteed to be shareable/file-mapped resident pages that are already excluded
// from GlobalMemoryStatusEx().ullAvailPhys.
inline size_t win_shared_mapped_ws_bytes(size_t working_set_bytes, size_t private_usage_bytes) {
    return working_set_bytes > private_usage_bytes ? (working_set_bytes - private_usage_bytes) : 0;
}

// Windows read-ahead mode: unset keeps the existing default (on), 0/off/false/no turns it off, 1/on/true/yes
// forces it on, and auto enables the per-prefill ReadFile warm-up only when host RAM is not comfortably larger
// than the unresident mapped cold experts, remaining conversation cache headroom, and OS headroom (or while the
// initial mapping is running or host pages were dropped).
enum class WindowsReadAheadMode { kOn, kOff, kAuto };

inline WindowsReadAheadMode parse_windows_read_ahead_mode(const char* v) {
    if (!v || !v[0]) return WindowsReadAheadMode::kOn;
    if (v[0] == '0' && v[1] == '\0') return WindowsReadAheadMode::kOff;
    if (std::strcmp(v, "off") == 0 || std::strcmp(v, "false") == 0 || std::strcmp(v, "no") == 0)
        return WindowsReadAheadMode::kOff;
    if (std::strcmp(v, "auto") == 0) return WindowsReadAheadMode::kAuto;
    return WindowsReadAheadMode::kOn;
}

struct WinPrefillReadAheadDecision {
    bool enabled = true;
    size_t resident_cold_credit_bytes = 0;
    size_t unresident_cold_bytes = 0;
    size_t unparked_cache_bytes = 0;
    size_t need_bytes = 0;
};

inline WinPrefillReadAheadDecision win_prefill_read_ahead_eval(
    WindowsReadAheadMode mode, bool soft_mmap, bool mapper_done, bool host_pages_dropped, size_t avail_phys_bytes,
    size_t mapped_cold_bytes, size_t mapped_resident_ws_bytes, size_t conversation_cache_bytes,
    size_t conversation_cache_used_bytes, size_t headroom_bytes) {
    WinPrefillReadAheadDecision d;
    d.resident_cold_credit_bytes = std::min(mapped_cold_bytes, mapped_resident_ws_bytes);
    d.unresident_cold_bytes = mapped_cold_bytes - d.resident_cold_credit_bytes;
    d.unparked_cache_bytes = conversation_cache_bytes > conversation_cache_used_bytes
                                 ? (conversation_cache_bytes - conversation_cache_used_bytes)
                                 : 0;
    d.need_bytes = read_ahead_saturating_add(
        read_ahead_saturating_add(d.unresident_cold_bytes, d.unparked_cache_bytes), headroom_bytes);

    if (mode == WindowsReadAheadMode::kOff) {
        d.enabled = false;
        return d;
    }
    if (mode == WindowsReadAheadMode::kOn) {
        d.enabled = true;
        return d;
    }
    // Preserve the cold-start / memory-pressure warm-up: the mapped pages are not all resident yet, the engine
    // already selected its constrained mapped-expert budget, or host pages were dropped under pressure.
    if (!mapper_done || soft_mmap || host_pages_dropped || avail_phys_bytes == 0) {
        d.enabled = true;
        return d;
    }
    // Only skip the per-prefill ReadFile warm-up when remaining unresident cold experts plus unparked conversation
    // cache budget and headroom already fit in available physical RAM.
    d.enabled = avail_phys_bytes <= d.need_bytes;
    return d;
}

inline bool win_prefill_read_ahead_enabled(WindowsReadAheadMode mode, bool soft_mmap, bool mapper_done,
                                           bool host_pages_dropped, size_t avail_phys_bytes,
                                           size_t mapped_cold_bytes, size_t conversation_cache_bytes,
                                           size_t headroom_bytes, size_t mapped_resident_ws_bytes = 0,
                                           size_t conversation_cache_used_bytes = 0) {
    return win_prefill_read_ahead_eval(mode, soft_mmap, mapper_done, host_pages_dropped, avail_phys_bytes,
                                       mapped_cold_bytes, mapped_resident_ws_bytes, conversation_cache_bytes,
                                       conversation_cache_used_bytes, headroom_bytes)
        .enabled;
}

}  // namespace strata::poly
