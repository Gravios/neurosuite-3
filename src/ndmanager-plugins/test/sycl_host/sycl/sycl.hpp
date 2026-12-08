// sycl_host/sycl/sycl.hpp — a host-only stand-in for the few SYCL 2020 calls the
// ndmanager-plugins' SYCL backends make, for testing them where there is no
// SYCL compiler.
//
// The test build compiles a plugin's real process_<x>_sycl.cpp with an
// ordinary C++ compiler and this directory first on the include path, so
// <sycl/sycl.hpp> is this file.  The "device" is the host: malloc_device is
// malloc, memcpy is memcpy, and parallel_for runs the kernel body for every
// index (OpenMP threads when available).  The program then runs end to end,
// its "GPU" path included, and its output can be compared with its CPU path.
//
// What it checks: the host code (buffer sizes, copies, index arithmetic,
// fallbacks) and the kernel bodies, which are plain functions run as written.
// What it cannot check: that the real SYCL headers accept the calls, and the
// device-code rules (no exceptions, recursion or virtual calls in a kernel,
// by-value captures); those need DPC++ (icpx / icx).  Keep the backends to the
// calls this file declares, in the forms the SYCL 2020 specification gives
// (queue, device aspects and info, malloc_device / free, memcpy / memset /
// fill, parallel_for over range<1> and range<2>, atomic_ref::fetch_add).
//
// Environment, to exercise the fallbacks:
//   NS_SYCL_HOST_NO_GPU=1    the gpu_selector finds no device (queue throws)
//   NS_SYCL_HOST_NO_FP64=1   the device lacks aspect::fp64
//   NS_SYCL_HOST_MAX_ALLOC=n the device allows single allocations of n bytes at most
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <utility>

#define NS_SYCL_HOST_SHIM 1

namespace sycl {

class exception : public std::exception {
public:
    explicit exception(std::string w) : msg(std::move(w)) {}
    const char* what() const noexcept override { return msg.c_str(); }
private:
    std::string msg;
};

enum class aspect { fp64, fp16, gpu, cpu };

namespace info {
namespace device {
struct name {};
struct max_compute_units {};
struct global_mem_size {};
struct max_mem_alloc_size {};
}  // namespace device
}  // namespace info

class device {
public:
    bool has(aspect a) const
    {
        if (a == aspect::fp64) return std::getenv("NS_SYCL_HOST_NO_FP64") == nullptr;
        return a == aspect::gpu;
    }
    template <typename Param> auto get_info() const;
};
template <> inline auto device::get_info<info::device::name>() const { return std::string("host stand-in"); }
template <> inline auto device::get_info<info::device::max_compute_units>() const { return std::uint32_t(1); }
template <> inline auto device::get_info<info::device::global_mem_size>() const { return std::uint64_t(1) << 32; }
template <> inline auto device::get_info<info::device::max_mem_alloc_size>() const
{
    // NS_SYCL_HOST_MAX_ALLOC=<bytes> makes the stand-in report a small limit, to test
    // that a backend splits its work by it.
    const char* e = std::getenv("NS_SYCL_HOST_MAX_ALLOC");
    return e ? std::uint64_t(std::strtoull(e, nullptr, 10)) : (std::uint64_t(1) << 31);
}

// gpu_selector_v: SYCL 2020 makes it a callable that scores a device.
inline int gpu_selector_v(const device&) { return 1; }

template <int Dims> struct id;
template <> struct id<1> {
    std::size_t v[1];
    std::size_t operator[](int) const { return v[0]; }
    operator std::size_t() const { return v[0]; }
};
template <> struct id<2> {
    std::size_t v[2];
    std::size_t operator[](int d) const { return v[d]; }
};

template <int Dims> struct range;
template <> struct range<1> {
    std::size_t v[1];
    explicit range(std::size_t n) : v{n} {}
    std::size_t operator[](int) const { return v[0]; }
    std::size_t size() const { return v[0]; }
};
template <> struct range<2> {
    std::size_t v[2];
    range(std::size_t n0, std::size_t n1) : v{n0, n1} {}
    std::size_t operator[](int d) const { return v[d]; }
    std::size_t size() const { return v[0] * v[1]; }
};

class event {
public:
    void wait() {}
    void wait_and_throw() {}
};

class queue {
public:
    template <typename Selector>
    explicit queue(const Selector&)
    {
        if (std::getenv("NS_SYCL_HOST_NO_GPU"))
            throw exception("No device of requested type available (host stand-in)");
    }
    device get_device() const { return device{}; }

    event memcpy(void* dst, const void* src, std::size_t bytes)
    {
        if (bytes) std::memcpy(dst, src, bytes);
        return {};
    }
    event memset(void* dst, int value, std::size_t bytes)
    {
        if (bytes) std::memset(dst, value, bytes);
        return {};
    }
    template <typename T>
    event fill(T* dst, const T& value, std::size_t count)
    {
        for (std::size_t i = 0; i < count; ++i) dst[i] = value;
        return {};
    }

    template <typename Kernel>
    event parallel_for(range<1> r, Kernel k)
    {
        const long long n = static_cast<long long>(r[0]);
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
        for (long long i = 0; i < n; ++i) k(id<1>{{static_cast<std::size_t>(i)}});
        return {};
    }
    template <typename Kernel>
    event parallel_for(range<2> r, Kernel k)
    {
        const long long n0 = static_cast<long long>(r[0]);
        const std::size_t n1 = r[1];
#if defined(_OPENMP)
#pragma omp parallel for schedule(static)
#endif
        for (long long i = 0; i < n0; ++i)
            for (std::size_t j = 0; j < n1; ++j) k(id<2>{{static_cast<std::size_t>(i), j}});
        return {};
    }

    void wait() {}
    void wait_and_throw() {}
};

enum class memory_order { relaxed, acquire, release, acq_rel, seq_cst };
enum class memory_scope { work_item, sub_group, work_group, device, system };
namespace access {
enum class address_space { global_space, local_space, constant_space, private_space, generic_space };
}  // namespace access

// atomic_ref on host memory: std::atomic_ref (the kernels run on host threads).
template <typename T, memory_order Order, memory_scope Scope,
          access::address_space Space = access::address_space::generic_space>
class atomic_ref {
public:
    explicit atomic_ref(T& ref) : r(ref) {}
    T fetch_add(T v) const { return r.fetch_add(v, std::memory_order_relaxed); }
    T load() const { return r.load(std::memory_order_relaxed); }
private:
    mutable std::atomic_ref<T> r;
};

template <typename T>
T* malloc_device(std::size_t count, const queue&)
{
    return static_cast<T*>(std::malloc(count ? count * sizeof(T) : 1));
}
inline void free(void* p, const queue&) { std::free(p); }

}  // namespace sycl
