/***************************************************************************
    process_medianthreshold_sycl.cpp  --  SYCL (Intel GPU) path of
                                          process_medianthreshold

    The Metal path's method (process_medianthreshold_metal.cpp): one work-item
    per sample of a frame-aligned chunk counts it in its channel's histogram
    (an atomic add); the medians are read off the histograms on the CPU
    (medianthreshold_hist.h), so they equal medianOf()'s exactly.  The data are
    copied to the device a chunk at a time.  Compiled with -fsycl
    (ns_gpu_add_sycl), and for the tests against the host stand-in for SYCL
    (test/sycl_host).

    copyright  (C) 2026 neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "process_medianthreshold_sycl.h"

#include "medianthreshold_hist.h"
#include "ns_sycl.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>

bool syclMedianThresholdGpuPresent()
{
    return nsSyclOpenGpu(false, false).has_value();
}

bool syclChannelMedians(const short* data, long long frames, int nChannels,
                        std::vector<long double>& medians, bool verbose, std::size_t chunkBytes)
{
    medians.clear();
    if (frames < 1 || nChannels < 1) return false;
    // Per-bin counts are 32-bit: one channel may contribute at most 2^32 - 1.
    if (frames > 0xFFFFFFFFLL) return false;
    std::optional<sycl::queue> q = nsSyclOpenGpu(verbose, false);
    if (!q) return false;

    const std::size_t frameElems = static_cast<std::size_t>(nChannels);
    const long long chunkFrames =
        std::max<long long>(1, static_cast<long long>(chunkBytes / (frameElems * sizeof(short))));
    const long long stageFrames = std::min(chunkFrames, frames);
    const std::size_t histElems = frameElems * kMtBins;
    std::vector<std::uint32_t> counts(histElems);
    std::uint32_t* dHist = nullptr;
    short* dStage = nullptr;

    bool ok = nsSyclTry("process_medianthreshold", [&] {
        dHist  = sycl::malloc_device<std::uint32_t>(histElems, *q);
        dStage = sycl::malloc_device<short>(static_cast<std::size_t>(stageFrames) * frameElems, *q);
        if (!dHist || !dStage) return;
        q->memset(dHist, 0, histElems * sizeof(std::uint32_t)).wait();
        const std::uint32_t nCh = static_cast<std::uint32_t>(nChannels);
        for (long long f0 = 0; f0 < frames; f0 += chunkFrames) {
            const long long nf = std::min(chunkFrames, frames - f0);
            const std::size_t count = static_cast<std::size_t>(nf) * frameElems;
            q->memcpy(dStage, data + f0 * nChannels, count * sizeof(short)).wait();
            const short* stage = dStage;
            std::uint32_t* hist = dHist;
            q->parallel_for(sycl::range<1>(count), [=](sycl::id<1> i) {
                const std::size_t k = i[0];
                const std::uint32_t ch = static_cast<std::uint32_t>(k % nCh);
                sycl::atomic_ref<std::uint32_t, sycl::memory_order::relaxed,
                                 sycl::memory_scope::device,
                                 sycl::access::address_space::global_space>
                    bin(hist[static_cast<std::size_t>(ch) * kMtBins + mtBinOf(stage[k])]);
                bin.fetch_add(1u);
            }).wait_and_throw();
        }
        q->memcpy(counts.data(), dHist, histElems * sizeof(std::uint32_t)).wait();
    });
    if (ok && (!dHist || !dStage)) {
        std::fprintf(stderr, "process_medianthreshold: SYCL device memory allocation failed; using the CPU\n");
        ok = false;
    }
    if (dHist) sycl::free(dHist, *q);
    if (dStage) sycl::free(dStage, *q);
    if (!ok) return false;
    if (verbose)
        std::printf("[SYCL medianthreshold] %d channels x %lld samples\n", nChannels, frames);
    mtMediansFromHistograms(counts.data(), frames, nChannels, medians);
    return true;
}
