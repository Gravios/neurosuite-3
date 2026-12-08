// process_spikegrouper — Intel GPU (SYCL) helpers, the Metal helpers' twins
// (process_spikegrouper_metal.h): the same arguments and results.  Each
// returns false (and leaves its output alone) when there is no SYCL GPU or
// the GPU work fails; the caller then computes the same thing on the CPU.
#ifndef PROCESS_SPIKEGROUPER_SYCL_H
#define PROCESS_SPIKEGROUPER_SYCL_H

#include <vector>

// Whether a SYCL GPU is there; opens it once, saying which with `verbose`.
bool syclSpikeGrouperAvailable(bool verbose);

// median(|x|) of each channel chs[0..nv) (rank nSamples / 2 of abs((int)x)).
bool syclAbsMedians(const short* data, long nSamples, int nChannels,
                    const int* chs, int nv, std::vector<int>& medians, bool verbose);

// counts[i * nv + j] = events of channel i with an event of channel j within
// +-window samples (0 on the diagonal or when either list is empty).
bool syclCoincidenceCounts(const std::vector<std::vector<long>>& events, int window,
                           std::vector<long>& counts);

// Releases the queue before the SYCL runtime shuts down.
void syclSpikeGrouperRelease();

#endif
