/***************************************************************************
    process_spikegrouper_sycl.cpp  --  SYCL (Intel GPU) helpers of
                                       process_spikegrouper

    As the Metal helpers (process_spikegrouper_metal.cpp): the noise medians
    from exact per-channel histograms of |x| (atomic adds on the GPU, read
    off on the CPU), and the coincidence counts with one work-item per
    channel pair (sgCoincidence, spikegrouper_core.h).  Both equal the CPU
    path's results exactly; detection stays on the CPU.  Compiled with
    -fsycl (ns_gpu_add_sycl), and for the tests against the host stand-in
    for SYCL (test/sycl_host).

    copyright  (C) 2026 neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "process_spikegrouper_sycl.h"

#include "ns_sycl.h"
#include "spikegrouper_core.h"

#include <cstdint>
#include <cstdio>
#include <optional>

namespace {
// Never destroyed (allocated, not a static object): a SYCL object destroyed during static
// destruction, as after an exit() on an error, may outlive the SYCL runtime.  The normal
// end of the program releases it explicitly.
std::optional<sycl::queue>& g_q = *new std::optional<sycl::queue>();
bool g_tried = false;
}  // namespace

bool syclSpikeGrouperAvailable(bool verbose)
{
    if (!g_tried) {
        g_tried = true;
        g_q = nsSyclOpenGpu(verbose, false);
    }
    return g_q.has_value();
}

void syclSpikeGrouperRelease()
{
    g_q.reset();
    g_tried = true;
}

bool syclAbsMedians(const short* data, long nSamples, int nChannels,
                    const int* chs, int nv, std::vector<int>& medians, bool verbose)
{
    if (nSamples < 1 || nv < 1 || static_cast<long long>(nSamples) > 0xFFFFFFFFLL) return false;
    if (!syclSpikeGrouperAvailable(verbose)) return false;
    sycl::queue& q = *g_q;
    const std::size_t n = static_cast<std::size_t>(nSamples);
    const std::size_t histElems = static_cast<std::size_t>(nv) * kSgBins;
    // Channel-major copy of the group's channels (coalesced reads on the GPU).
    std::vector<short> compact(n * static_cast<std::size_t>(nv));
    for (int k = 0; k < nv; ++k)
        for (std::size_t s = 0; s < n; ++s)
            compact[static_cast<std::size_t>(k) * n + s] = data[s * nChannels + chs[k]];
    std::vector<std::uint32_t> hist(histElems);
    short* dData = nullptr;
    std::uint32_t* dHist = nullptr;
    bool ok = nsSyclTry("process_spikegrouper", [&] {
        dData = sycl::malloc_device<short>(compact.size(), q);
        dHist = sycl::malloc_device<std::uint32_t>(histElems, q);
        if (!dData || !dHist) return;
        q.memcpy(dData, compact.data(), compact.size() * sizeof(short)).wait();
        q.memset(dHist, 0, histElems * sizeof(std::uint32_t)).wait();
        const short* d = dData;
        std::uint32_t* h = dHist;
        q.parallel_for(sycl::range<2>(static_cast<std::size_t>(nv), n), [=](sycl::id<2> id) {
            const std::size_t k = id[0], s = id[1];
            sycl::atomic_ref<std::uint32_t, sycl::memory_order::relaxed,
                             sycl::memory_scope::device,
                             sycl::access::address_space::global_space>
                bin(h[k * kSgBins + sgAbsBin(d[k * n + s])]);
            bin.fetch_add(1u);
        }).wait_and_throw();
        q.memcpy(hist.data(), dHist, histElems * sizeof(std::uint32_t)).wait();
    });
    if (ok && (!dData || !dHist)) {
        std::fprintf(stderr, "process_spikegrouper: SYCL device memory allocation failed; using the CPU\n");
        ok = false;
    }
    if (dData) sycl::free(dData, q);
    if (dHist) sycl::free(dHist, q);
    if (!ok) return false;
    if (verbose) std::printf("  SYCL noise medians\n");
    const long rank = nSamples / 2;
    medians.assign(static_cast<std::size_t>(nv), 0);
    for (int k = 0; k < nv; ++k) {
        long seen = 0;
        for (std::uint32_t b = 0; b < kSgBins; ++b) {
            seen += hist[static_cast<std::size_t>(k) * kSgBins + b];
            if (seen > rank) { medians[k] = static_cast<int>(b); break; }
        }
    }
    return true;
}

bool syclCoincidenceCounts(const std::vector<std::vector<long>>& events, int window,
                           std::vector<long>& counts)
{
    const int nv = static_cast<int>(events.size());
    if (nv < 1 || !syclSpikeGrouperAvailable(false)) return false;
    sycl::queue& q = *g_q;
    std::vector<std::uint32_t> offsets(static_cast<std::size_t>(nv) + 1, 0);
    for (int c = 0; c < nv; ++c) {
        const std::size_t next = offsets[c] + events[c].size();
        if (next > 0xFFFFFFFFu) return false;
        offsets[c + 1] = static_cast<std::uint32_t>(next);
    }
    std::vector<std::int64_t> flat(offsets[nv] ? offsets[nv] : 1);
    for (int c = 0; c < nv; ++c)
        for (std::size_t k = 0; k < events[c].size(); ++k) flat[offsets[c] + k] = events[c][k];
    const std::size_t nPairs = static_cast<std::size_t>(nv) * nv;
    std::vector<std::uint32_t> out(nPairs);
    std::int64_t* dEv = nullptr;
    std::uint32_t* dOff = nullptr;
    std::uint32_t* dOut = nullptr;
    bool ok = nsSyclTry("process_spikegrouper", [&] {
        dEv  = sycl::malloc_device<std::int64_t>(flat.size(), q);
        dOff = sycl::malloc_device<std::uint32_t>(offsets.size(), q);
        dOut = sycl::malloc_device<std::uint32_t>(nPairs, q);
        if (!dEv || !dOff || !dOut) return;
        q.memcpy(dEv, flat.data(), flat.size() * sizeof(std::int64_t)).wait();
        q.memcpy(dOff, offsets.data(), offsets.size() * sizeof(std::uint32_t)).wait();
        const std::int64_t* ev = dEv;
        const std::uint32_t* off = dOff;
        std::uint32_t* o = dOut;
        const std::int64_t win = window;
        const int nvv = nv;
        q.parallel_for(sycl::range<1>(nPairs), [=](sycl::id<1> id) {
            const int i = static_cast<int>(id[0] / static_cast<std::size_t>(nvv));
            const int j = static_cast<int>(id[0] % static_cast<std::size_t>(nvv));
            o[id[0]] = sgCoincidence(i, j, ev, off, win);
        }).wait_and_throw();
        q.memcpy(out.data(), dOut, nPairs * sizeof(std::uint32_t)).wait();
    });
    if (ok && (!dEv || !dOff || !dOut)) {
        std::fprintf(stderr, "process_spikegrouper: SYCL device memory allocation failed; using the CPU\n");
        ok = false;
    }
    if (dEv) sycl::free(dEv, q);
    if (dOff) sycl::free(dOff, q);
    if (dOut) sycl::free(dOut, q);
    if (!ok) return false;
    counts.assign(out.begin(), out.end());
    return true;
}
