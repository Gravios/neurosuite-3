/***************************************************************************
    process_medianfilter_sycl.cpp  --  SYCL (Intel GPU) path of
                                       process_medianfilter

    One work-item per (channel, tile of MF_TILE frames) runs mfTile
    (medianfilter_core.h), the kernel the CUDA and Metal paths run, on the
    chunk in device memory; each keeps its sorted window in a device scratch
    buffer.  The queue is opened once (syclMedianFilterAvailable) and the
    buffers grow with the largest chunk.  Any SYCL error makes a call return
    false, and the program continues on the CPU.

    Compiled with -fsycl (ns_gpu_add_sycl), and for the tests against the
    host stand-in for SYCL (test/sycl_host, ndm_sycl_host_twin).

    copyright  (C) 2026 neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "ns_sycl.h"

#include "medianfilter_core.h"

#include <optional>

namespace {

struct MfSycl {
    std::optional<sycl::queue> q;
    short* dIn = nullptr;
    short* dOut = nullptr;
    short* dWin = nullptr;
    size_t inCap = 0, outCap = 0, winCap = 0;
    bool tried = false;
};
// Never destroyed (allocated, not a static object): a SYCL object destroyed during static
// destruction, as after an exit() on an error, may outlive the SYCL runtime.  The normal
// end of the program releases it explicitly.
MfSycl& g = *new MfSycl();

// Device buffer of at least n elements (replaced when too small).
bool ensure(short*& p, size_t& cap, size_t n)
{
    if (n <= cap && p) return true;
    if (p) sycl::free(p, *g.q);
    p = sycl::malloc_device<short>(n ? n : 1, *g.q);
    cap = p ? n : 0;
    return p != nullptr;
}

}  // namespace

bool syclMedianFilterAvailable(bool verbose)
{
    if (!g.tried) {
        g.tried = true;
        g.q = nsSyclOpenGpu(verbose, false);
    }
    return g.q.has_value();
}

bool syclMedianFilterChunk(const short* data, short* filtered, long long nFrames,
                           int nChannels, int windowHalfLength, bool verbose)
{
    if (!syclMedianFilterAvailable(verbose)) return false;
    const int w = windowHalfLength;
    const long long nTiles = (nFrames + MF_TILE - 1) / MF_TILE;
    const long long nItems = nTiles * nChannels;
    const size_t inElems  = static_cast<size_t>(nFrames + 2LL * w) * nChannels;
    const size_t outElems = static_cast<size_t>(nFrames) * nChannels;
    const size_t winElems = static_cast<size_t>(2 * w + 1) * static_cast<size_t>(nItems);
    bool ok = nsSyclTry("process_medianfilter", [&] {
        if (!ensure(g.dIn, g.inCap, inElems) || !ensure(g.dOut, g.outCap, outElems)
            || !ensure(g.dWin, g.winCap, winElems))
            return;
        // `data` is frame 0; the chunk starts w frames before it.
        g.q->memcpy(g.dIn, data - static_cast<long long>(w) * nChannels, inElems * sizeof(short)).wait();
        const short* in = g.dIn;
        short* out = g.dOut;
        short* win = g.dWin;
        const int nCh = nChannels;
        g.q->parallel_for(sycl::range<1>(static_cast<size_t>(nItems)), [=](sycl::id<1> i) {
            const long long item = static_cast<long long>(i[0]);
            // Consecutive items take consecutive channels of one tile.
            mfTile(static_cast<int>(item % nCh), item / nCh, in, out, nFrames, nCh, w,
                   win + item, nItems);
        }).wait_and_throw();
        g.q->memcpy(filtered, g.dOut, outElems * sizeof(short)).wait();
    });
    if (ok && (!g.dIn || !g.dOut || !g.dWin)) {
        std::fprintf(stderr, "process_medianfilter: SYCL device memory allocation failed\n");
        ok = false;
    }
    return ok;
}

// Frees the device buffers and the queue before the SYCL runtime shuts down
// (a SYCL object destroyed during static destruction may outlive it).
void syclMedianFilterRelease()
{
    if (g.q) {
        if (g.dIn) sycl::free(g.dIn, *g.q);
        if (g.dOut) sycl::free(g.dOut, *g.q);
        if (g.dWin) sycl::free(g.dWin, *g.q);
    }
    g = MfSycl{};
    g.tried = true;
}
