// decomposecollisions_core.h — process_decomposecollisions' screening step as
// plain functions, shared by the CPU path and the SYCL path
// (process_decomposecollisions_sycl.cpp), so the two compute it alike.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef DECOMPOSECOLLISIONS_CORE_H
#define DECOMPOSECOLLISIONS_CORE_H

#include <cmath>
#include <cstddef>

// Pearson correlation of a[0..L) and b[0..L), single precision; 0 for a
// constant vector.
inline float pdcPearson(const float* a, const float* b, int L)
{
    float ma = 0.f, mb = 0.f;
    for (int i = 0; i < L; ++i) { ma += a[i]; mb += b[i]; }
    ma /= L; mb /= L;
    float num = 0.f, da2 = 0.f, db2 = 0.f;
    for (int i = 0; i < L; ++i) {
        const float ac = a[i] - ma, bc = b[i] - mb;
        num += ac * bc; da2 += ac * ac; db2 += bc * bc;
    }
    const float denom = std::sqrt(da2 * db2);
    return (denom > 1e-12f) ? num / denom : 0.f;
}

// Phase 1 for spike i: 1 when its peak-to-peak is below minAmp (not
// screened); -2 when its unit has no template (tmplOfSpike[i] < 0); else the
// correlation of its window [cLo, cLo + winLen) samples with its unit's
// normalised template there.  Waveforms are [n_spk][n_samp][n_sites]
// (stride = n_samp * n_sites); tmplNorm holds the templates' normalised
// waveforms the same way, one per template index.
inline float pdcScreen(std::size_t i, const float* wfAll, int stride, const int* tmplOfSpike,
                       const float* tmplNorm, int cLo, int winLen, int nSites, float minAmp)
{
    const float* wf = wfAll + i * static_cast<std::size_t>(stride);
    float mx = wf[0], mn = wf[0];
    for (int j = 1; j < stride; ++j) { mx = wf[j] > mx ? wf[j] : mx; mn = wf[j] < mn ? wf[j] : mn; }
    if (mx - mn < minAmp) return 1.f;
    const int t = tmplOfSpike[i];
    if (t < 0) return -2.f;
    const std::size_t off = static_cast<std::size_t>(cLo) * nSites;
    return pdcPearson(wf + off, tmplNorm + static_cast<std::size_t>(t) * stride + off, winLen * nSites);
}

#endif
