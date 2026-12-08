// spikegrouper_core.h — process_spikegrouper's GPU work-items as plain
// functions (process_spikegrouper_sycl.cpp; the Metal kernels compute the same).
//
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef SPIKEGROUPER_CORE_H
#define SPIKEGROUPER_CORE_H

#include <cstdint>

// Bins per channel for the noise median: |x| as an int, 0 .. 32768 (as the
// CPU's abs((int)x)).
constexpr std::uint32_t kSgBins = 32769;

inline std::uint32_t sgAbsBin(short v) { return static_cast<std::uint32_t>(v < 0 ? -static_cast<int>(v) : v); }

// The number of events of channel i with at least one event of channel j
// within +-window samples (buildCoincidenceMatrix's count); 0 for i == j or
// an empty list.  Events of channel c: events[offsets[c] .. offsets[c + 1]),
// sorted.
inline std::uint32_t sgCoincidence(int i, int j, const std::int64_t* events,
                                   const std::uint32_t* offsets, std::int64_t window)
{
    const std::uint32_t bi = offsets[i], ni = offsets[i + 1] - bi;
    const std::uint32_t bj = offsets[j], nj = offsets[j + 1] - bj;
    if (i == j || ni == 0 || nj == 0) return 0;
    std::uint32_t n = 0;
    for (std::uint32_t k = 0; k < ni; ++k) {
        const std::int64_t t = events[bi + k];
        const std::int64_t lo = t - window, hi = t + window;
        std::uint32_t a = 0, b = nj;                       // lower_bound(lo)
        while (a < b) {
            const std::uint32_t mid = (a + b) / 2;
            if (events[bj + mid] < lo) a = mid + 1; else b = mid;
        }
        if (a < nj && events[bj + a] <= hi) ++n;
    }
    return n;
}

#endif
