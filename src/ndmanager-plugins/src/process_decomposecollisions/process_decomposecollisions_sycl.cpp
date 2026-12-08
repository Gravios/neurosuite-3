/***************************************************************************
    process_decomposecollisions_sycl.cpp  --  SYCL (Intel GPU) path of
                                              process_decomposecollisions

    The screening step (phase 1) on the GPU: one work-item per spike runs
    pdcScreen (decomposecollisions_core.h), the function the CPU path runs, so
    the candidates are the CPU path's.  The decomposition of the candidates
    (phase 2) stays on the CPU.  Compiled with -fsycl (ns_gpu_add_sycl), and
    for the tests against the host stand-in for SYCL (test/sycl_host).

    copyright  (C) 2026 neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "decomposecollisions_core.h"
#include "ns_sycl.h"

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
// no GPU (the CPU then screens).
bool pdcSyclScreen(const float* wfAll, std::size_t nSpk, int stride, const int* tmplOfSpike,
                   const float* tmplNorm, int nTmpl, int cLo, int winLen, int nSites,
                   float minAmp, float* bsc)
{
    if (nSpk == 0) return true;
    if (!pdcSyclAvailable(false)) return false;
    sycl::queue& q = *g_q;
    const std::size_t wfElems = nSpk * static_cast<std::size_t>(stride);
    const std::size_t tElems = static_cast<std::size_t>(nTmpl > 0 ? nTmpl : 1) * stride;
    float* dWf = nullptr;
    float* dT = nullptr;
    int* dIdx = nullptr;
    float* dOut = nullptr;
    bool ok = nsSyclTry("process_decomposecollisions", [&] {
        dWf  = sycl::malloc_device<float>(wfElems, q);
        dT   = sycl::malloc_device<float>(tElems, q);
        dIdx = sycl::malloc_device<int>(nSpk, q);
        dOut = sycl::malloc_device<float>(nSpk, q);
        if (!dWf || !dT || !dIdx || !dOut) return;
        q.memcpy(dWf, wfAll, wfElems * sizeof(float)).wait();
        if (nTmpl > 0) q.memcpy(dT, tmplNorm, static_cast<std::size_t>(nTmpl) * stride * sizeof(float)).wait();
        q.memcpy(dIdx, tmplOfSpike, nSpk * sizeof(int)).wait();
        const float* wf = dWf;
        const float* t = dT;
        const int* idx = dIdx;
        float* out = dOut;
        q.parallel_for(sycl::range<1>(nSpk), [=](sycl::id<1> i) {
            out[i[0]] = pdcScreen(i[0], wf, stride, idx, t, cLo, winLen, nSites, minAmp);
        }).wait_and_throw();
        q.memcpy(bsc, dOut, nSpk * sizeof(float)).wait();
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
