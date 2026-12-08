// medianthreshold_hist.h — process_medianthreshold's exact per-channel median
// from a histogram (the SYCL path; the Metal path does the same in its own file).
//
// Bins per channel: one per value the program's |x| can take.  It takes |x|
// in place in a short, so x = -32768 stays -32768 (the smallest value) and
// every other x becomes 0..32767.  Bin 0 holds -32768 and bin v + 1 holds v,
// so bin order is value order and the median is read off the cumulative
// counts exactly as std::nth_element finds it (medianOf in
// process_medianthreshold.cpp: the middle value for an odd count, the mean of
// the two middle values, as (int + int) / 2.0L, for an even one).
//
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef MEDIANTHRESHOLD_HIST_H
#define MEDIANTHRESHOLD_HIST_H

#include <cstddef>
#include <cstdint>
#include <vector>

constexpr std::uint32_t kMtBins = 32769;

inline std::uint32_t mtBinOf(short v) { return v < 0 ? 0u : static_cast<std::uint32_t>(v) + 1u; }

inline short mtBinValue(std::uint32_t bin)
{
    return bin == 0 ? static_cast<short>(-32768) : static_cast<short>(bin - 1);
}

// The value of rank `rank` (0-based, ascending) in one channel's histogram.
inline short mtValueAtRank(const std::uint32_t* hist, long long rank)
{
    long long seen = 0;
    for (std::uint32_t b = 0; b < kMtBins; ++b) {
        seen += hist[b];
        if (seen > rank) return mtBinValue(b);
    }
    return mtBinValue(kMtBins - 1);   // not reached when the counts add up
}

// medianOf() of every channel, from nChannels consecutive histograms.
inline void mtMediansFromHistograms(const std::uint32_t* counts, long long frames, int nChannels,
                                    std::vector<long double>& medians)
{
    const long long mid = frames / 2;
    medians.resize(static_cast<std::size_t>(nChannels));
    for (int c = 0; c < nChannels; ++c) {
        const std::uint32_t* h = counts + static_cast<std::size_t>(c) * kMtBins;
        if (frames % 2 == 1)
            medians[c] = mtValueAtRank(h, mid);
        else
            medians[c] = (mtValueAtRank(h, mid - 1) + mtValueAtRank(h, mid)) / 2.0L;
    }
}

#endif
