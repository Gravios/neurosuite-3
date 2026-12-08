// process_medianthreshold — Intel GPU (SYCL) median per channel.
#ifndef PROCESS_MEDIANTHRESHOLD_SYCL_H
#define PROCESS_MEDIANTHRESHOLD_SYCL_H

#include <cstddef>
#include <vector>

// As metalChannelMedians (process_medianthreshold_metal.h): the exact median
// of every channel of interleaved, already |x|-ed data, from per-channel
// histograms built on the GPU and read off on the CPU (medianthreshold_hist.h),
// so the result equals the CPU path's.  Returns false, leaving `medians`
// empty, with no SYCL GPU or when the GPU work fails (a message for a
// failure); the caller then uses the CPU path.  chunkBytes bounds the chunk
// copied to the device at a time (tests pass a small one).
bool syclChannelMedians(const short* data, long long frames, int nChannels,
                        std::vector<long double>& medians, bool verbose,
                        std::size_t chunkBytes = std::size_t(64) << 20);

// Whether a SYCL GPU is there (for the test, which says SKIPPED without one).
bool syclMedianThresholdGpuPresent();

#endif
