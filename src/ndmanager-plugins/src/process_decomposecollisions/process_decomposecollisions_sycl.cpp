/***************************************************************************
    process_decomposecollisions_sycl.cpp  --  SYCL (Intel GPU) path of
                                              process_decomposecollisions

    The screening step (phase 1) on the GPU: one work-item per spike runs
    pdcScreen (decomposecollisions_core.h), the function the CPU path runs, so
    the candidates are the CPU path's.  The decomposition of the candidates
    (phase 2) stays on the CPU.  The waveforms are screened in chunks that fit
    the device's single-allocation limit.  Compiled with -fsycl (ns_gpu_add_sycl), and
    for the tests against the host stand-in for SYCL (test/sycl_host).

    copyright  (C) 2026 neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "decomposecollisions_core.h"
#include "ns_sycl.h"

#include <algorithm>
#include <cstdio>
#include <optional>

namespace {
// Never destroyed (allocated, not a static object): a SYCL object destroyed during static
// destruction, as after an exit() on an error, may outlive the SYCL runtime.  The normal
// end of the program releases it explicitly.
std::optional<sycl::queue>& g_q = *new std::optional<sycl::queue>();
bool g_tried = false;
}  // namespace

bool pdcSyclAvailable(bool verbose)
{
    if (!g_tried) {
        g_tried = true;
        g_q = nsSyclOpenGpu(verbose, false, stderr);   // this program reports on stderr
    }
    return g_q.has_value();
}

void pdcSyclRelease()
{
    g_q.reset();
    g_tried = true;
}

// bsc[i] = pdcScreen(i, ...) for every spike; false on a SYCL error or with
// no GPU (the CPU then screens).  The waveforms go to the device in chunks of
// spikes that fit the device's single-allocation limit (about 4 GB on Intel
// GPUs) and at most 1 GiB, so a large group screens on the GPU too.
bool pdcSyclScreen(const float* wfAll, std::size_t nSpk, int stride, const int* tmplOfSpike,
                   const float* tmplNorm, int nTmpl, int cLo, int winLen, int nSites,
                   float minAmp, float* bsc)
{
    if (nSpk == 0) return true;
    if (!pdcSyclAvailable(false)) return false;
    sycl::queue& q = *g_q;
    const std::size_t rowBytes = static_cast<std::size_t>(stride) * sizeof(float);
    std::size_t limit = static_cast<std::size_t>(
        q.get_device().get_info<sycl::info::device::max_mem_alloc_size>());
    if (limit == 0 || limit > (std::size_t(1) << 30)) limit = std::size_t(1) << 30;
    const std::size_t chunk = std::max<std::size_t>(1, std::min(nSpk, limit / rowBytes));
    const std::size_t tElems = static_cast<std::size_t>(nTmpl > 0 ? nTmpl : 1) * stride;
    float* dWf = nullptr;
    float* dT = nullptr;
    int* dIdx = nullptr;
    float* dOut = nullptr;
    bool ok = nsSyclTry("process_decomposecollisions", [&] {
        dWf  = sycl::malloc_device<float>(chunk * stride, q);
        dT   = sycl::malloc_device<float>(tElems, q);
        dIdx = sycl::malloc_device<int>(chunk, q);
        dOut = sycl::malloc_device<float>(chunk, q);
        if (!dWf || !dT || !dIdx || !dOut) return;
        if (nTmpl > 0) q.memcpy(dT, tmplNorm, static_cast<std::size_t>(nTmpl) * stride * sizeof(float)).wait();
        for (std::size_t s0 = 0; s0 < nSpk; s0 += chunk) {
            const std::size_t n = std::min(chunk, nSpk - s0);
            q.memcpy(dWf, wfAll + s0 * stride, n * rowBytes).wait();
            q.memcpy(dIdx, tmplOfSpike + s0, n * sizeof(int)).wait();
            const float* wf = dWf;
            const float* t = dT;
            const int* idx = dIdx;
            float* out = dOut;
            q.parallel_for(sycl::range<1>(n), [=](sycl::id<1> i) {
                out[i[0]] = pdcScreen(i[0], wf, stride, idx, t, cLo, winLen, nSites, minAmp);
            }).wait_and_throw();
            q.memcpy(bsc + s0, dOut, n * sizeof(float)).wait();
        }
    });
    if (ok && (!dWf || !dT || !dIdx || !dOut)) {
        std::fprintf(stderr, "process_decomposecollisions: SYCL device memory allocation failed; using the CPU\n");
        ok = false;
    }
    if (dWf) sycl::free(dWf, q);
    if (dT) sycl::free(dT, q);
    if (dIdx) sycl::free(dIdx, q);
    if (dOut) sycl::free(dOut, q);
    return ok;
}
