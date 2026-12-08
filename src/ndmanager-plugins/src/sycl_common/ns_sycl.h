// ns_sycl.h — the SYCL GPU the ndmanager-plugins' SYCL backends run on.
//
// Included only by process_<x>_sycl.cpp (compiled with -fsycl, by icpx on
// Linux or icx on Windows; see ns_gpu_add_sycl in cmake/GpuBackends.cmake).
//
// nsSyclOpenGpu() opens a queue on the first GPU the SYCL runtime offers (the
// variable ONEAPI_DEVICE_SELECTOR chooses among several, as for every SYCL
// program).  It returns no queue, and with `verbose` says why, when there is
// none, or when the program needs double precision and the GPU has none (Intel
// Arc A-series and most integrated GPUs lack fp64); the program then uses its
// CPU path.  The messages go to `log` (stdout, or stderr for a program whose
// standard output is data or which reports on stderr).
//
// nsSyclTry() runs work that enqueues and waits, and turns a SYCL error into
// false with a message, so the caller can continue on the CPU.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <sycl/sycl.hpp>

#include <cstdio>
#include <optional>
#include <string>

inline std::optional<sycl::queue> nsSyclOpenGpu(bool verbose, bool needFp64,
                                                std::FILE* log = stdout)
{
    std::optional<sycl::queue> q;
    try {
        q.emplace(sycl::gpu_selector_v);
    } catch (const sycl::exception& e) {
        if (verbose) std::fprintf(log, "  no usable SYCL GPU (%s); using the CPU path\n", e.what());
        return std::nullopt;
    }
    const sycl::device dev = q->get_device();
    if (needFp64 && !dev.has(sycl::aspect::fp64)) {
        if (verbose)
            std::fprintf(log, "  SYCL GPU %s has no double precision; using the CPU path\n",
                        dev.get_info<sycl::info::device::name>().c_str());
        return std::nullopt;
    }
    if (verbose)
        std::fprintf(log, "  SYCL device: %s (%u compute units, %.1f GB)\n",
                    dev.get_info<sycl::info::device::name>().c_str(),
                    static_cast<unsigned>(dev.get_info<sycl::info::device::max_compute_units>()),
                    static_cast<double>(dev.get_info<sycl::info::device::global_mem_size>()) / 1073741824.0);
    return q;
}

template <typename F>
inline bool nsSyclTry(const char* program, F&& submit)
{
    try {
        submit();
        return true;
    } catch (const sycl::exception& e) {
        std::fprintf(stderr, "%s: SYCL error: %s\n", program, e.what());
        return false;
    }
}
