/***************************************************************************
    process_butterworth_sycl.cpp  --  SYCL (Intel GPU) path of
                                      process_butterworth

    The same work as the CUDA path (process_butterworth_cuda.cu): one work-item
    per (channel, block) unit runs bwUnit -> bwFilterBlock (core/butterworth.hpp,
    shared with the CPU path) on the chunk held in device memory, with the
    element-major forward-pass scratch.  Double precision needs a GPU with
    fp64 (Intel Arc A-series and most integrated GPUs have none); without it
    bwSyclOpen declines and the program runs on the CPU.  Any SYCL error
    makes a call return false, and the program continues on the CPU.

    Compiled with -fsycl (icpx on Linux, icx on Windows; ns_gpu_add_sycl).
    The tests also compile it against a host stand-in for SYCL
    (test/sycl_host, ndm_sycl_host_twin), so the GPU path is checked against
    the CPU path where there is no SYCL compiler.

    copyright  (C) 2026 neurosuite-3 contributors
    SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "ns_sycl.h"

#include <neurosuite/core/butterworth.hpp>

#include <utility>

namespace {

struct BwSyclHandle {
    explicit BwSyclHandle(sycl::queue queue) : q(std::move(queue)) {}
    sycl::queue q;
    bool useDouble = false;
    int nCh = 0, M = 0;
    long long B = 0, maxChunkRows = 0, maxOutRows = 0, maxUnits = 0;
    short* dIn = nullptr;
    short* dOut = nullptr;
    void* dScratch = nullptr;
    BwCoefs<double> cd{};
    BwCoefs<float> cf{};
};

template <typename T>
void bwSyclLaunch(BwSyclHandle* h, long long row0, long long nRows, long long c0, long long c1,
                  const BwCoefs<T>& coefs, T* scratch)
{
    const long long nUnits = ((c1 - c0 + h->B - 1) / h->B) * h->nCh;
    const short* in = h->dIn;
    short* out = h->dOut;
    const int nCh = h->nCh, M = h->M;
    const long long B = h->B;
    const BwCoefs<T> c = coefs;              // captured by value: the kernel's copy
    h->q.parallel_for(sycl::range<1>(static_cast<size_t>(nUnits)), [=](sycl::id<1> i) {
        bwUnit<T>(static_cast<long long>(i[0]), in, row0, nRows, nCh, c0, c1, M, B, c,
                  scratch, nUnits, out);
    }).wait_and_throw();
}

}  // namespace

void* bwSyclOpen(bool verbose, bool useDouble)
{
    std::optional<sycl::queue> q = nsSyclOpenGpu(verbose, useDouble);
    if (!q) return nullptr;
    BwSyclHandle* h = new BwSyclHandle(std::move(*q));
    h->useDouble = useDouble;
    return h;
}

void bwSyclFree(void* handle)
{
    BwSyclHandle* h = static_cast<BwSyclHandle*>(handle);
    if (!h) return;
    if (h->dIn) sycl::free(h->dIn, h->q);
    if (h->dOut) sycl::free(h->dOut, h->q);
    if (h->dScratch) sycl::free(h->dScratch, h->q);
    delete h;
}

bool bwSyclAlloc(void* handle, const BwCoefs<double>& cd, const BwCoefs<float>& cf, int nCh,
                 long long maxChunkRows, long long maxOutRows, int M, long long B)
{
    BwSyclHandle* h = static_cast<BwSyclHandle*>(handle);
    h->cd = cd; h->cf = cf;
    h->nCh = nCh; h->M = M; h->B = B;
    h->maxChunkRows = maxChunkRows; h->maxOutRows = maxOutRows;
    h->maxUnits = ((maxOutRows + B - 1) / B) * nCh;
    const size_t scratchElems = static_cast<size_t>(B + 2LL * M) * static_cast<size_t>(h->maxUnits);
    const bool ok = nsSyclTry("process_butterworth", [&] {
        h->dIn  = sycl::malloc_device<short>(static_cast<size_t>(maxChunkRows) * nCh, h->q);
        h->dOut = sycl::malloc_device<short>(static_cast<size_t>(maxOutRows) * nCh, h->q);
        if (h->useDouble) h->dScratch = sycl::malloc_device<double>(scratchElems, h->q);
        else              h->dScratch = sycl::malloc_device<float>(scratchElems, h->q);
    });
    if (ok && (!h->dIn || !h->dOut || !h->dScratch)) {
        std::fprintf(stderr, "process_butterworth: SYCL device memory allocation failed\n");
        return false;
    }
    return ok;
}

bool bwSyclChunk(void* handle, const short* chunk, long long row0, long long rows,
                 long long nRows, long long c0, long long c1, short* out)
{
    BwSyclHandle* h = static_cast<BwSyclHandle*>(handle);
    return nsSyclTry("process_butterworth", [&] {
        h->q.memcpy(h->dIn, chunk, static_cast<size_t>(rows) * h->nCh * sizeof(short)).wait();
        if (h->useDouble)
            bwSyclLaunch<double>(h, row0, nRows, c0, c1, h->cd, static_cast<double*>(h->dScratch));
        else
            bwSyclLaunch<float>(h, row0, nRows, c0, c1, h->cf, static_cast<float*>(h->dScratch));
        h->q.memcpy(out, h->dOut, static_cast<size_t>(c1 - c0) * h->nCh * sizeof(short)).wait();
    });
}
