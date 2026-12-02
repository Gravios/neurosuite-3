/***************************************************************************
                     process_extractemg.cpp
                     ----------------------
    EMG component identification, removal and event extraction for
    multichannel extracellular .dat recordings.

    copyright            : (C) 2026 neurosuite-3 contributors

 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

/**
 * @file process_extractemg.cpp
 * @brief Identify, subtract and detect EMG events on a multichannel .dat.
 *
 * Two methods.  --method bands (default) is in process_extractemg_bands.cpp:
 * the EMG as one distant, amplitude-modulated source, estimated band by
 * band and subtracted only where its envelope says it is.  The rest of this
 * comment is --method ica, the FastICA port; both share the events, the
 * waveforms and the metadata file.
 *
 * Pipeline summary (--method ica)
 * -------------------------------
 * Per spikeDetection group:
 *
 *   PASS 1  (small subsample, in-memory)
 *     - read up to noiseDurationSec seconds of dat starting at noiseStartSec
 *     - per-channel mean removal
 *     - 4-th order Butterworth high-pass at hpFreq, every downsample-th sample
 *     - FastICA (pow3) on it: one component started from the direction of a
 *       source equal on every channel, kept when its loading is within cos
 *       0.8 of uniform; else (or --ica-search all) the deflation search,
 *       keeping the most uniform component.  Loading As, unmixing row Ws.
 *
 *   PASS 2  (streaming, full file, chunked)
 *     - read the original .dat in batches of about chunkSamples samples
 *     - the EMG trace, per sample: the mean over the channels of
 *           r[t,c] = xh[t,c] / As[c]
 *       (xh: the channel de-meaned and high-passed, zero-phase, at
 *       traceHpFreq, default hpFreq, 0 = full band), leaving out the
 *       channels more than 3 robust SDs from the channels' median, so a
 *       spike on a few channels stays out of it; with --trace projection,
 *           EMG_au[t]  =  Σc  ( raw[t,c] - μ[c] ) * Ws[c]
 *       high-passed afterwards; the threshold from it over the ID window
 *     - write 1-channel int16( EMG_au )  to <session>.emg.N
 *     - when the loading is flat (cos(As, 1) >= minFlatness, default 0.9),
 *       read the .dat again and subtract:
 *           clean[t,c] = raw[t,c] - As[c] * EMG_au[t]
 *       writing multichannel clean[] to <session>-emgclean.dat (the
 *       channels of a group that is not flat are copied unchanged)
 *     - smooth |EMG_au| with a boxcar of envelopeWindowMs and detect peaks
 *       above threshold separated by at least refractorySamples
 *
 *   PASS 3  (waveform extraction, mmap-based)
 *     - mmap the original .dat
 *     - for each event time, extract a spikeLength-sample window of the
 *       group's channels into <session>.spk.emg.N
 *
 *   FINALLY
 *     - write timestamps to <session>.res.emg.N  (int64-LE, sample index)
 *     - append per-group entry to <session>.emg.meta.yaml
 *
 * Channels not in any group pass through unchanged into the cleaned dat.
 * Multiple groups overlap-share input but write to disjoint columns of the
 * cleaned dat, so the order of group processing does not matter — except
 * that we read the original (not the cleaned) dat for every group, so EMG
 * subtractions across groups are all relative to the raw signal.  This is
 * the same convention used by the MATLAB toolbox.
 *
 * File formats (binary, little-endian, no header except where noted)
 * ------------------------------------------------------------------
 *   <session>.dat                  N_samples × nChannels × int16 (raw)
 *   <session>-emgclean.dat         same shape, EMG-subtracted
 *   <session>.emg.N                N_samples × int16 (EMG_au scaled)
 *   <session>.res.emg.N            N_events × int64    (sample index)
 *   <session>.spk.emg.N            N_events × spikeLength × nChan(g) × int16
 *   <session>.emg.meta.yaml        text sidecar, one record per group
 */

#define _LARGEFILE_SOURCE
#define _FILE_OFFSET_BITS 64

#include "process_extractemg.h"
#include "process_extractemg_gpu.h"
#include "progressbar.h"      // BlockProgress — stage progress on the terminal

#include <algorithm>
#include <chrono>
#include <neurosuite/core/fileio64.hpp>
#include <neurosuite/core/fileops.hpp>
#include <cerrno>
#include <climits>
#include <cmath>
#include <numbers>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include <neurosuite/core/mappedfile.hpp>   // read-only whole-file map (mmap / Windows)

#ifdef _OPENMP
#  include <omp.h>
#endif

using std::cerr;
using std::cout;
using std::endl;
using std::string;
using std::vector;

static const char *programVersion = "process_extractemg 1.0 (2026)";

// =============================================================================
//  Butterworth 4-th order high-pass
// =============================================================================
//
// Cascade two 2-nd order RBJ-cookbook biquads with the analytic Q values
// of a 4-th order Butterworth (Q1 = 1/(2 sin(π/8)) ≈ 1.3066,
//                              Q2 = 1/(2 sin(3π/8)) ≈ 0.5412).
// Each section uses transposed direct form II for numerical stability,
// keeping its own (z1, z2) memory across step() calls.
// =============================================================================

void Butter4HP::reset()
{
    z1_[0] = z2_[0] = 0.0;
    z1_[1] = z2_[1] = 0.0;
}

void Butter4HP::design(double cutoffHz, double sampleRateHz)
{
    // Standard Butterworth 4-th order Q values for two cascaded biquads.
    static const double Qs[2] = {
        1.0 / (2.0 * std::sin( std::numbers::pi       / 8.0)),   // ≈ 1.3066
        1.0 / (2.0 * std::sin((3.0*std::numbers::pi)  / 8.0))    // ≈ 0.5412
    };

    const double w0    = 2.0 * std::numbers::pi * cutoffHz / sampleRateHz;
    const double cosw0 = std::cos(w0);

    for (int k = 0; k < 2; ++k) {
        const double Q     = Qs[k];
        const double alpha = std::sin(w0) / (2.0 * Q);

        // High-pass biquad coefficients (RBJ cookbook):
        const double b0 =  (1.0 + cosw0) * 0.5;
        const double b1 = -(1.0 + cosw0);
        const double b2 =  (1.0 + cosw0) * 0.5;
        const double a0 =   1.0 + alpha;
        const double a1 =  -2.0 * cosw0;
        const double a2 =   1.0 - alpha;

        const double inv_a0 = 1.0 / a0;
        b0_[k] = b0 * inv_a0;
        b1_[k] = b1 * inv_a0;
        b2_[k] = b2 * inv_a0;
        a1_[k] = a1 * inv_a0;
        a2_[k] = a2 * inv_a0;
    }
    reset();
}

double Butter4HP::step(double x)
{
    // Transposed direct form II, stage 0 → stage 1
    double y;
    for (int k = 0; k < 2; ++k) {
        y       = b0_[k] * x + z1_[k];
        z1_[k]  = b1_[k] * x - a1_[k] * y + z2_[k];
        z2_[k]  = b2_[k] * x - a2_[k] * y;
        x       = y;
    }
    return x;
}

// =============================================================================
//  Symmetric Jacobi eigendecomposition
// =============================================================================
//
// Classic two-sided Jacobi sweep: at each step pick the largest off-diagonal
// element and rotate it to zero.  Iterates until off-diagonal sum is below a
// tolerance or maxSweeps × n²/2 rotations have been performed.
//
// For n ≤ ~64 (our regime) this converges in single-digit sweeps and is
// quicker than calling out to LAPACK.  No external dependency.
// =============================================================================

bool jacobiEigenSym(vector<double> &A,
                    int n,
                    vector<double> &eigenvalues,
                    vector<double> &eigenvectors,
                    int maxSweeps)
{
    eigenvalues.assign(n, 0.0);
    eigenvectors.assign((size_t)n * n, 0.0);
    for (int i = 0; i < n; ++i) eigenvectors[(size_t)i * n + i] = 1.0;

    auto offDiagFrobSq = [&](void) -> double {
        double s = 0.0;
        for (int p = 0; p < n; ++p)
            for (int q = p + 1; q < n; ++q) {
                double v = A[(size_t)p * n + q];
                s += 2.0 * v * v;
            }
        return s;
    };

    const double initialOff = offDiagFrobSq();
    if (initialOff == 0.0) {
        for (int i = 0; i < n; ++i)
            eigenvalues[i] = A[(size_t)i * n + i];
        return true;
    }

    const double tol     = 1e-14 * initialOff;
    const int    maxIter = maxSweeps * (n * (n - 1)) / 2;

    int iter = 0;
    while (iter < maxIter) {
        // Find largest off-diagonal magnitude
        int    p = 0, q = 1;
        double maxAbs = 0.0;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j) {
                double v = std::fabs(A[(size_t)i * n + j]);
                if (v > maxAbs) { maxAbs = v; p = i; q = j; }
            }
        if (offDiagFrobSq() < tol) break;
        if (maxAbs == 0.0) break;

        const double app = A[(size_t)p * n + p];
        const double aqq = A[(size_t)q * n + q];
        const double apq = A[(size_t)p * n + q];

        const double phi = (aqq - app) / (2.0 * apq);
        double t;
        if (std::fabs(phi) > 1e15) {
            t = 1.0 / (2.0 * phi);
        } else {
            t = (phi >= 0.0)
              ?  1.0 / ( phi + std::sqrt(1.0 + phi * phi))
              :  1.0 / ( phi - std::sqrt(1.0 + phi * phi));
        }
        const double c = 1.0 / std::sqrt(1.0 + t * t);
        const double s = t * c;

        // Update A: rotation in (p,q) plane
        A[(size_t)p * n + p] = app - t * apq;
        A[(size_t)q * n + q] = aqq + t * apq;
        A[(size_t)p * n + q] = 0.0;
        A[(size_t)q * n + p] = 0.0;

        for (int i = 0; i < n; ++i) {
            if (i == p || i == q) continue;
            double aip = A[(size_t)i * n + p];
            double aiq = A[(size_t)i * n + q];
            A[(size_t)i * n + p] =  c * aip - s * aiq;
            A[(size_t)p * n + i] =  A[(size_t)i * n + p];
            A[(size_t)i * n + q] =  s * aip + c * aiq;
            A[(size_t)q * n + i] =  A[(size_t)i * n + q];
        }

        // Update eigenvector matrix: V = V * R
        for (int i = 0; i < n; ++i) {
            double vip = eigenvectors[(size_t)i * n + p];
            double viq = eigenvectors[(size_t)i * n + q];
            eigenvectors[(size_t)i * n + p] =  c * vip - s * viq;
            eigenvectors[(size_t)i * n + q] =  s * vip + c * viq;
        }
        ++iter;
    }

    for (int i = 0; i < n; ++i)
        eigenvalues[i] = A[(size_t)i * n + i];

    return iter < maxIter;
}

// =============================================================================
//  FastICA — Hyvärinen's fixed-point algorithm
// =============================================================================
//
// Faithful port of fpica.m (deflation, pow3, no finetune, no stabilisation)
// preceded by an inline pcamat / whitenv equivalent.  Variable names mirror
// the MATLAB source so the correspondence is auditable line-for-line.
//
// MATLAB convention (column-major) — used in the labbox source:
//     X         (nch × N, mean-removed)        — input
//     C = X*X'/N                                — channel covariance
//     [E, D]                                    — pcamat: E columns are
//                                                 eigenvectors, D = diag(d)
//     wm  = D^(-1/2) E'                         — whitening matrix
//     dwm = E D^(1/2)                           — dewhitening matrix
//     Z   = wm * X                              — whitened data (nch × N)
//
//     for round = 1..K:
//         w  = randn(nch);  w -= B B' w;  w /= ||w||
//         while not converged:
//             w   -= B B' w;  w /= ||w||
//             wOld = w
//             w    = (Z * (Z' * w).^3) / N - 3 w     ← pow3 update (case 10)
//             w   /= ||w||
//             if ||w - wOld|| < eps OR ||w + wOld|| < eps: converged
//         B(:,round) = w
//         A(:,round) = dwm * w
//         W(round,:) = w' * wm
//
// C++ convention (row-major, sample-major) — what we use here:
//     X is laid out as N rows of nch contiguous channels, X[t*nch + c].
//     Spatial covariance:  C[i,j] = sum_t X[t*nch+i] * X[t*nch+j] / N.
//     Whitening: per sample t, Z[t,:] = WM * X[t,:]^T.
//     Pow3 update: y[t]      = sum_c Z[t,c] * w[c]   (contiguous in c)
//                  y[t]      = y[t]^3
//                  newW[c]   = sum_t Z[t,c] * y[t] / N - 3 w[c]   (one
//                              pass through Z, accumulating into newW
//                              while reading Z sample-by-sample so the
//                              inner loop is again contiguous in c).
//
// The two re-writes preserve the MATLAB algorithm exactly while being
// memory-bandwidth-friendly when N ≫ nch (the regime of interest:
// N ≈ 10⁵–10⁶, nch ≈ 4–32).
//
// =============================================================================

bool fastIcaDeflationPow3(const std::vector<double> &X,    // N × nch (row-major)
                          int                       nch,
                          int                       N,
                          int                       K,
                          std::vector<double>      &A,     // nch × K (column-major: A[c + nch*k])
                          std::vector<double>      &W,     // K × nch (row-major:    W[k*nch + c])
                          int                      &outIterTotal,
                          int                      &outAcceptedK,
                          double                    epsilon,
                          int                       maxIterations,
                          int                       failureLimit,
                          uint64_t                  seed,
                          Pow3Kernel               *pow3Kernel,
                          const std::function<void(double)> &onProgress,
                          const std::vector<double> *firstStart)
{
    outIterTotal = 0;
    outAcceptedK = 0;
    A.assign((size_t)nch * K, 0.0);
    W.assign((size_t)K * nch, 0.0);
    if (nch <= 0 || N <= 0 || K <= 0 || K > nch) return false;

    // ----- spatial covariance C = X^T * X / N (nch × nch) -----
    // X is sample-major (N × nch row-major), so C[i,j] = sum_t X[t,i]*X[t,j]/N
    std::vector<double> C((size_t)nch * nch, 0.0);
    for (int t = 0; t < N; ++t) {
        const double *row = X.data() + (size_t)t * nch;
        for (int i = 0; i < nch; ++i) {
            const double xi = row[i];
            for (int j = i; j < nch; ++j)
                C[(size_t)i * nch + j] += xi * row[j];
        }
    }
    for (int i = 0; i < nch; ++i)
        for (int j = i; j < nch; ++j) {
            C[(size_t)i * nch + j] /= (double)N;
            C[(size_t)j * nch + i] = C[(size_t)i * nch + j];
        }

    // ----- eigendecompose C -----
    std::vector<double> eigval, eigvec;
    if (!jacobiEigenSym(C, nch, eigval, eigvec, 200)) return false;

    // pcamat sorts eigenvalues in MATLAB; FastICA does not require it
    // mathematically, but an explicit descending sort makes the output
    // reproducible regardless of Jacobi's traversal order.
    const double eigClamp = 1e-12;
    std::vector<int> order(nch);
    for (int i = 0; i < nch; ++i) order[i] = i;
    std::sort(order.begin(), order.end(),
              [&](int a, int b) { return eigval[a] > eigval[b]; });

    // E (nch × nch, columns are eigenvectors in DESCENDING eigenvalue order)
    std::vector<double> E((size_t)nch * nch, 0.0);
    std::vector<double> dvec((size_t)nch, 0.0);
    for (int j = 0; j < nch; ++j) {
        const int src = order[j];
        dvec[j] = std::max(eigval[src], eigClamp);
        for (int i = 0; i < nch; ++i)
            E[(size_t)i * nch + j] = eigvec[(size_t)i * nch + src];
    }

    // wm  = D^(-1/2) E^T  (nch × nch)         row-major
    // dwm = E D^(1/2)     (nch × nch)         row-major
    std::vector<double> WM((size_t)nch * nch, 0.0);
    std::vector<double> DWM((size_t)nch * nch, 0.0);
    for (int i = 0; i < nch; ++i) {
        const double sqi = 1.0 / std::sqrt(dvec[i]);
        for (int j = 0; j < nch; ++j) {
            // wm[i,j]  = (1/sqrt(d_i)) * E[j,i]
            WM[(size_t)i * nch + j] = sqi * E[(size_t)j * nch + i];
            // dwm[i,j] = E[i,j] * sqrt(d_j)
            DWM[(size_t)i * nch + j] = E[(size_t)i * nch + j] * std::sqrt(dvec[j]);
        }
    }

    // ----- whiten data: Z = X * WM^T  (sample-major: Z[t,:] = WM * X[t,:]^T) -----
    // Z is N × nch, row-major; per-sample matrix-vector product.
    std::vector<double> Z((size_t)N * nch, 0.0);
    for (int t = 0; t < N; ++t) {
        const double *xrow = X.data() + (size_t)t * nch;
        double       *zrow = Z.data() + (size_t)t * nch;
        for (int i = 0; i < nch; ++i) {
            const double *WMi = WM.data() + (size_t)i * nch;
            double s = 0.0;
            for (int c = 0; c < nch; ++c) s += WMi[c] * xrow[c];
            zrow[i] = s;
        }
    }

    // ----- pow3 kernel preparation -----
    // If a GPU kernel was passed in, upload Z once.  prepare() may
    // refuse (returns false) for problems that are too small to benefit
    // — in that case we silently fall back to the inline CPU code.
    // The Cpu kernel (--backend cpu, or the factory's fallback) runs the
    // same pow3StepCpu as the inline code but on its own copy of Z, one
    // more N × nch doubles per probe; the inline code is used instead.
    bool useExternalKernel = false;
    if (pow3Kernel && pow3Kernel->backend() != IcaBackend::Cpu) {
        if (pow3Kernel->prepare(Z, nch, N)) {
            useExternalKernel = true;
        } else {
            std::fprintf(stderr,
                "process_extractemg: pow3 kernel prepare() declined; "
                "using built-in CPU pow3 sweep\n");
        }
    }

    // ----- RNG -----
    std::mt19937_64 rng(seed ? seed : std::random_device{}());
    std::normal_distribution<double> ndist(0.0, 1.0);

    // B accumulates accepted unit vectors as columns (nch × K, column-major
    // for fast B^T w / B p inner products).  Layout: B[c + nch*k].
    std::vector<double> B((size_t)nch * K, 0.0);
    int    accepted    = 0;
    int    numFailures = 0;
    int    iterTotal   = 0;

    std::vector<double> w(nch), wOld(nch);
    std::vector<double> proj((size_t)K), newW((size_t)nch);
    std::vector<double> pow3Partials;     // pow3StepCpu scratch

    auto orthoAgainstB = [&](double *vec) {
        // proj_k = sum_c B[c, k] * vec[c]
        for (int k = 0; k < accepted; ++k) {
            double s = 0.0;
            const double *Bk = B.data() + (size_t)nch * k;
            for (int c = 0; c < nch; ++c) s += Bk[c] * vec[c];
            proj[(size_t)k] = s;
        }
        // vec -= sum_k B[:, k] * proj_k
        for (int k = 0; k < accepted; ++k) {
            const double pk = proj[(size_t)k];
            const double *Bk = B.data() + (size_t)nch * k;
            for (int c = 0; c < nch; ++c) vec[c] -= Bk[c] * pk;
        }
    };

    auto normalize = [&](double *vec) -> double {
        double s2 = 0.0;
        for (int c = 0; c < nch; ++c) s2 += vec[c] * vec[c];
        const double n = std::sqrt(s2);
        if (n > 0.0) for (int c = 0; c < nch; ++c) vec[c] /= n;
        return n;
    };

    bool firstStartUsed = (firstStart == nullptr || (int)firstStart->size() != nch);
    while (accepted < K) {

        if (!firstStartUsed) {
            // For whitened data z = WM x = WM A s, the row that extracts the
            // source whose loading is `start` points along WM · start.
            firstStartUsed = true;
            for (int i = 0; i < nch; ++i) {
                double s = 0.0;
                for (int c = 0; c < nch; ++c) s += WM[(size_t)i * nch + c] * (*firstStart)[(size_t)c];
                w[i] = s;
            }
        } else {
            // initial random vector
            for (int c = 0; c < nch; ++c) w[c] = ndist(rng);
        }

        orthoAgainstB(w.data());
        if (normalize(w.data()) == 0.0) {
            ++numFailures;
            if (numFailures > failureLimit) {
                outIterTotal = iterTotal;
                outAcceptedK = accepted;
                return false;
            }
            continue;
        }

        for (int c = 0; c < nch; ++c) wOld[c] = 0.0;

        bool converged = false;
        int  iter      = 0;
        for (; iter < maxIterations; ++iter) {

            orthoAgainstB(w.data());
            normalize(w.data());

            // termination: ||w - wOld|| < eps  OR  ||w + wOld|| < eps
            {
                double dm = 0.0, dp = 0.0;
                for (int c = 0; c < nch; ++c) {
                    const double a = w[c] - wOld[c];
                    const double b = w[c] + wOld[c];
                    dm += a * a;
                    dp += b * b;
                }
                if (std::sqrt(dm) < epsilon || std::sqrt(dp) < epsilon) {
                    converged = true;
                    break;
                }
            }

            // wOld := w (saved for next iteration's convergence test)
            for (int c = 0; c < nch; ++c) wOld[c] = w[c];

            // ── Pow3 update (fpica.m case 10):
            //
            //   y[t]    = ( Z * w )[t]   = sum_c Z[t,c] * w[c]   (contig)
            //   y[t]    = y[t]^3
            //   newW[c] = ( Z^T * y )[c] / N   -   3 * w[c]
            //
            // We fuse the Z^T * y step into a single sample-major sweep:
            //
            //   for t in 0..N:
            //       row = Z[t, :]
            //       yt  = (sum_c row[c] * w[c]) ^ 3
            //       newW[c] += row[c] * yt
            //
            // → newW[c] = sum_t Z[t,c] * y[t]   (only one Z pass needed)
            //
            // Then divide by N and subtract 3*w.

            // Dispatch the pow3 step to the injected kernel when one was
            // accepted by prepare(); otherwise run the inline CPU OMP
            // sweep below.  Both paths produce the same newW value
            // newW[c] = ( Σ_t Z[t,c] * (Σ_c' Z[t,c']*w[c'])^3 ) / N
            //           − 3 * w[c]
            // so the rest of the FastICA outer loop is identical.

            if (useExternalKernel) {
                if (!pow3Kernel->step(w.data(), newW.data())) {
                    std::fprintf(stderr,
                        "process_extractemg: pow3Kernel->step() failed; "
                        "aborting FastICA call\n");
                    if (pow3Kernel) pow3Kernel->destroy();
                    return false;
                }
                // Kernel returns newW already divided by N and with the
                // -3*w term applied.  Skip the inline CPU code.
                for (int c = 0; c < nch; ++c) w[c] = newW[(size_t)c];
                normalize(w.data());
                continue;
            }

            // ── CPU pow3 update: fixed row blocks, block sums added in
            // order, so the step (and so the whole FastICA path) is the same
            // for any thread count and on every rerun (pow3StepCpu).
            pow3StepCpu(Z.data(), nch, N, w.data(), newW.data(), pow3Partials);
            for (int c = 0; c < nch; ++c) w[c] = newW[(size_t)c];

            normalize(w.data());
        }

        iterTotal += iter;

        if (!converged) {
            ++numFailures;
            if (numFailures > failureLimit) {
                outIterTotal = iterTotal;
                outAcceptedK = accepted;
                return false;
            }
            continue;   // retry this round
        }

        // Accept: B[:, accepted] = w   (column-major in B: B[c + nch*k])
        {
            double *Bk = B.data() + (size_t)nch * accepted;
            for (int c = 0; c < nch; ++c) Bk[c] = w[c];
        }

        // A[:, accepted] = dwm * w   (column-major in A: A[c + nch*k])
        for (int i = 0; i < nch; ++i) {
            double s = 0.0;
            const double *DWMi = DWM.data() + (size_t)i * nch;
            for (int c = 0; c < nch; ++c) s += DWMi[c] * w[c];
            A[(size_t)i + (size_t)nch * accepted] = s;
        }

        // W[accepted, :] = w^T * wm   (row-major in W)
        for (int j = 0; j < nch; ++j) {
            double s = 0.0;
            for (int i = 0; i < nch; ++i)
                s += w[i] * WM[(size_t)i * nch + j];
            W[(size_t)accepted * nch + j] = s;
        }

        ++accepted;
        numFailures = 0;
        if (onProgress) onProgress((double)accepted / K);
    }

    outIterTotal = iterTotal;
    outAcceptedK = accepted;
    return accepted == K;
}

// =============================================================================
//  CLI parsing
// =============================================================================

static void usage(const char *prog)
{
    fprintf(stderr,
        "\n%s — identify, remove and detect EMG events from a .dat\n"
        "\nusage: %s -n N -s SR -c GROUPS [options] basename\n"
        "\n"
        "Required:\n"
        "  -n  N            total number of channels in <basename>.dat\n"
        "  -s  SR           sampling rate (Hz)\n"
        "  -c  GROUPS       channel groups, colon-separated, comma-separated\n"
        "                   channel indices (0-based) within each group\n"
        "                       e.g.  0,1,2,3:8,9,10,11   for two 4-ch groups\n"
        "                   Each group is conventionally one probe; channels\n"
        "                   in a group must be disjoint from channels in\n"
        "                   other groups (one probe per channel).\n"
        "  basename         session basename (no extension)\n"
        "\n"
        "Optional:\n"
        "  -i  IDS          comma-separated output IDs, one per group\n"
        "                   (used in <basename>.{emg,res.emg,spk.emg}.<id>\n"
        "                    filenames and as the metadata 'id' field).\n"
        "                   Default: 1,2,..,nGroups.\n"
        "                       e.g.  -i 0,1   for two probes with IDs 0 and 1\n"
        "\n"
        "Event-detection / waveform options (defaults shown):\n"
        "  -w  W            samples per event waveform                  (32)\n"
        "  -p  P            peak sample index within waveform           (16)\n"
        "  -f  F            high-pass cutoff for component ID (Hz)     (100)\n"
        "  -H  F            zero-phase high-pass of the EMG trace before it is\n"
        "                   subtracted and its envelope taken (Hz)    (= -f)\n"
        "                   0 = full band\n"
        "  -t  T            threshold = T * MAD(|EMG_au|)               (5.0)\n"
        "  -e  MS           envelope smoothing window (ms)              (20)\n"
        "  -r  R            refractory period (samples)                  (0=auto)\n"
        "  -l  L            peak search length (samples)                 (0=auto)\n"
        "  -d  D            downsample factor for ID pass                (3)\n"
        "  -B  S            ID-pass start time (s)                       (0)\n"
        "  -Z  S            ID-pass duration (s)                        (60)\n"
        "  -k  N            chunk size for streaming (samples/channel) (1<<20)\n"
        "\n"
        "Output toggles:\n"
        "  --no-clean       skip writing  <basename>-emgclean.dat\n"
        "  --no-emg-trace   skip writing  <basename>.emg.N\n"
        "  --no-waveforms   skip writing  <basename>.spk.emg.N\n"
        "\n"
        "Method:\n"
        "  --method M       bands (default): the EMG as one flat, amplitude-modulated\n"
        "                   source, estimated band by band; removed only in the\n"
        "                   EMG band and, by the gain, only where it is.\n"
        "                   ica: the FastICA port (the options under\n"
        "                   Identification and Removal, -f -H -d -B -Z)\n"
        "\n"
        "Bands method:\n"
        "  --emg-band L,H   nothing is removed under L or over H (Hz)  (30,2000)\n"
        "  --band-edges F,..  the edges between, Hz             (60,100,200,600)\n"
        "  --envelope-from F  the EMG envelope is the power of the estimate\n"
        "                   from F Hz up                                 (200)\n"
        "  --gain G         power (default): the cleaned signal's band power is\n"
        "                   unbiased in the bursts; wiener: least waveform\n"
        "                   error; full: gain 1 at all times and frequencies,\n"
        "                   the whole flat component (a re-referencing)\n"
        "  --gain-window MS envelope smoothing for the gain (ms)          (50)\n"
        "  --burst-factor X a burst is where the envelope power is over X times\n"
        "                   its quiet level                                (5)\n"
        "  --min-rank-one S clean a group only when the bursts' excess\n"
        "                   covariance is one source: leading share >= S (0.8)\n"
        "                   (and its loading flat: --min-flatness)\n"
        "\n"
        "Identification (ica):\n"
        "  --ica-search S   uniform (default): one FastICA component, started\n"
        "                   from a source equal on every channel, kept when its\n"
        "                   loading is within cos 0.8 of uniform, else the full\n"
        "                   search; all: the full deflation search always\n"
        "\n"
        "Removal (ica; --min-flatness for both methods):\n"
        "  --trace M        robust (default): the EMG trace is, per sample, the\n"
        "                   mean over the channels of the high-passed signal\n"
        "                   divided by the loading, leaving out the channels more\n"
        "                   than 3 robust SDs from their median (spikes);\n"
        "                   projection: (x - mu) . Ws, which carries the spikes\n"
        "                   into every channel\n"
        "  --min-flatness C a group is cleaned only when its loading is within\n"
        "                   cos C of the uniform vector, else its channels are\n"
        "                   copied unchanged                             (0.9)\n"
        "\n"
        "Compute backend (FastICA pow3 inner kernel):\n"
        "  --backend NAME   one of: auto cpu cuda hip sycl accelerate\n"
        "                   (default auto).  auto picks: CUDA > HIP > SYCL > CPU;\n"
        "                   accelerate (Apple BLAS, macOS) only when named.\n"
        "                   Falls back to CPU if requested backend is\n"
        "                   compiled out or no device is reachable.\n"
        "\n"
        "  -v               verbose\n"
        "  -V               print version and exit\n"
        "  -h               show this help\n",
        programVersion, prog);
}

static bool parseGroups(const char *spec,
                        vector<vector<int>> &out,
                        int nChannels)
{
    out.clear();
    string cur;
    auto flushGroup = [&](void) -> bool {
        if (cur.empty()) return true;
        vector<int> g;
        size_t start = 0;
        while (start <= cur.size()) {
            size_t comma = cur.find(',', start);
            string tok = (comma == string::npos)
                         ? cur.substr(start)
                         : cur.substr(start, comma - start);
            if (!tok.empty()) {
                int ch = std::atoi(tok.c_str());
                if (ch < 0 || ch >= nChannels) {
                    cerr << "process_extractemg: channel " << ch
                         << " out of range [0, " << nChannels << ")\n";
                    return false;
                }
                g.push_back(ch);
            }
            if (comma == string::npos) break;
            start = comma + 1;
        }
        if (!g.empty()) out.push_back(g);
        cur.clear();
        return true;
    };

    for (const char *p = spec; *p; ++p) {
        if (*p == ':') {
            if (!flushGroup()) return false;
        } else if (*p != ' ' && *p != '\t') {
            cur.push_back(*p);
        }
    }
    if (!flushGroup()) return false;
    return !out.empty();
}

static bool parseArgs(int argc, char **argv, EmgArgs &args)
{
    string deferredGroupSpec;   // -c argument; parsed once nChannels is known
    bool   sawC = false;

    for (int i = 1; i < argc; ++i) {
        string a = argv[i];

        if (a == "-h" || a == "--help") { usage(argv[0]); std::exit(0); }
        if (a == "-V" || a == "--version") {
            printf("%s\n", programVersion); std::exit(0);
        }
        if (a == "-v") { args.verbose = true; continue; }
        if (a == "--no-clean")     { args.writeCleanDat = false;  continue; }
        if (a == "--no-emg-trace") { args.writeEmgTrace = false;  continue; }
        if (a == "--no-waveforms") { args.writeWaveforms = false; continue; }
        if (a == "--ica-search") {
            if (i + 1 >= argc) {
                cerr << "process_extractemg: --ica-search requires an argument\n";
                return false;
            }
            const string v = argv[++i];
            if (v == "all")          args.icaSearchAll = true;
            else if (v == "uniform") args.icaSearchAll = false;
            else {
                cerr << "process_extractemg: --ica-search takes uniform or all, not " << v << "\n";
                return false;
            }
            continue;
        }
        if (a == "--trace") {
            if (i + 1 >= argc) {
                cerr << "process_extractemg: --trace requires an argument\n";
                return false;
            }
            const string v = argv[++i];
            if (v == "projection")  args.traceProjection = true;
            else if (v == "robust") args.traceProjection = false;
            else {
                cerr << "process_extractemg: --trace takes robust or projection, not " << v << "\n";
                return false;
            }
            continue;
        }
        if (a == "--method") {
            if (i + 1 >= argc) { cerr << "process_extractemg: --method requires an argument\n"; return false; }
            const string v = argv[++i];
            if (v == "ica")        args.methodIca = true;
            else if (v == "bands") args.methodIca = false;
            else { cerr << "process_extractemg: --method takes bands or ica, not " << v << "\n"; return false; }
            continue;
        }
        if (a == "--gain") {
            if (i + 1 >= argc) { cerr << "process_extractemg: --gain requires an argument\n"; return false; }
            const string v = argv[++i];
            if (v == "power")       args.gainMode = 0;
            else if (v == "wiener") args.gainMode = 1;
            else if (v == "full")   args.gainMode = 2;
            else { cerr << "process_extractemg: --gain takes power, wiener or full, not " << v << "\n"; return false; }
            continue;
        }
        if (a == "--emg-band" || a == "--band-edges") {
            if (i + 1 >= argc) { cerr << "process_extractemg: " << a << " requires an argument\n"; return false; }
            vector<double> values;
            std::stringstream list(argv[++i]);
            string item;
            bool good = true;
            while (std::getline(list, item, ',')) {
                char *end = nullptr;
                const double v = std::strtod(item.c_str(), &end);
                if (item.empty() || *end != '\0' || !(v > 0.0)) good = false;
                values.push_back(v);
            }
            if (!good || (a == "--emg-band" && (values.size() != 2 || values[0] >= values[1]))) {
                cerr << "process_extractemg: " << a << " takes "
                     << (a == "--emg-band" ? "LOW,HIGH in Hz, LOW < HIGH" : "frequencies in Hz, comma-separated")
                     << ", not " << argv[i] << "\n";
                return false;
            }
            if (a == "--emg-band") { args.bandLow = values[0]; args.bandHigh = values[1]; }
            else                   args.bandEdges = values;
            continue;
        }
        if (a == "--envelope-from" || a == "--gain-window" || a == "--burst-factor" || a == "--min-rank-one") {
            if (i + 1 >= argc) { cerr << "process_extractemg: " << a << " requires an argument\n"; return false; }
            char *end = nullptr;
            const double v = std::strtod(argv[++i], &end);
            const bool share = a == "--min-rank-one";
            if (end == argv[i] || *end != '\0' || !(share ? (v >= 0.0 && v <= 1.0) : v > 0.0)) {
                cerr << "process_extractemg: " << a << " takes a "
                     << (share ? "number in [0, 1]" : "positive number") << ", not " << argv[i] << "\n";
                return false;
            }
            if (a == "--envelope-from")     args.envelopeFrom = v;
            else if (a == "--gain-window")  args.gainWindowMs = v;
            else if (a == "--burst-factor") args.burstFactor  = v;
            else                            args.minRankOne   = v;
            continue;
        }
        if (a == "--min-flatness") {
            if (i + 1 >= argc) {
                cerr << "process_extractemg: --min-flatness requires an argument\n";
                return false;
            }
            char *end = nullptr;
            args.minFlatness = std::strtod(argv[++i], &end);
            if (end == argv[i] || *end != '\0' || !(args.minFlatness >= 0.0 && args.minFlatness <= 1.0)) {
                cerr << "process_extractemg: --min-flatness takes a number in [0, 1], not "
                     << argv[i] << "\n";
                return false;
            }
            continue;
        }
        if (a == "--backend") {
            if (i + 1 >= argc) {
                cerr << "process_extractemg: --backend requires an argument\n";
                return false;
            }
            std::string err;
            args.backend = (int)icaBackendFromString(argv[++i], &err);
            if (!err.empty()) {
                cerr << "process_extractemg: " << err << "\n";
                return false;
            }
            continue;
        }

        auto need = [&](void) -> const char* {
            if (i + 1 >= argc) {
                cerr << "process_extractemg: option " << a
                     << " requires an argument\n";
                return nullptr;
            }
            return argv[++i];
        };

        if (a == "-n") { const char *v = need(); if (!v) return false; args.nChannels    = std::atoi(v); }
        else if (a == "-s") { const char *v = need(); if (!v) return false; args.samplingRate = std::atof(v); }
        else if (a == "-c") {
            const char *v = need(); if (!v) return false;
            deferredGroupSpec = v;
            sawC = true;
        }
        else if (a == "-i") {
            const char *v = need(); if (!v) return false;
            // Comma-separated integer IDs; parse into args.groupIds.
            args.groupIds.clear();
            string s = v;
            size_t start = 0;
            while (start <= s.size()) {
                size_t comma = s.find(',', start);
                string tok = (comma == string::npos)
                             ? s.substr(start)
                             : s.substr(start, comma - start);
                if (!tok.empty()) args.groupIds.push_back(std::atoi(tok.c_str()));
                if (comma == string::npos) break;
                start = comma + 1;
            }
        }
        else if (a == "-w") { const char *v = need(); if (!v) return false; args.spikeLength      = std::atoi(v); }
        else if (a == "-p") { const char *v = need(); if (!v) return false; args.peakSampleIndex  = std::atoi(v); }
        else if (a == "-f") { const char *v = need(); if (!v) return false; args.hpFreq           = std::atof(v); }
        else if (a == "-H") { const char *v = need(); if (!v) return false; args.traceHpFreq      = std::atof(v); }
        else if (a == "-t") { const char *v = need(); if (!v) return false; args.thresholdFactor  = std::atof(v); }
        else if (a == "-e") { const char *v = need(); if (!v) return false; args.envelopeWindowMs = std::atof(v); }
        else if (a == "-r") { const char *v = need(); if (!v) return false; args.refractorySamples = std::atoi(v); }
        else if (a == "-l") { const char *v = need(); if (!v) return false; args.peakSearchLength  = std::atoi(v); }
        else if (a == "-d") { const char *v = need(); if (!v) return false; args.downsample        = std::atoi(v); }
        else if (a == "-B") { const char *v = need(); if (!v) return false; args.noiseStartSec     = std::atof(v); }
        else if (a == "-Z") { const char *v = need(); if (!v) return false; args.noiseDurationSec  = std::atof(v); }
        else if (a == "-k") { const char *v = need(); if (!v) return false; args.chunkSamples      = std::atoll(v); }
        else if (a.size() > 0 && a[0] == '-') {
            cerr << "process_extractemg: unknown option " << a << "\n";
            return false;
        }
        else {
            if (!args.basename.empty()) {
                cerr << "process_extractemg: too many positional arguments\n";
                return false;
            }
            args.basename = a;
        }
    }

    if (args.basename.empty() || args.nChannels <= 0
        || args.samplingRate <= 0.0 || !sawC) {
        cerr << "process_extractemg: missing required argument(s)\n";
        usage(argv[0]);
        return false;
    }

    // Now that -n has been seen, parse the deferred -c group specification.
    if (!parseGroups(deferredGroupSpec.c_str(), args.groupChannels, args.nChannels)) {
        cerr << "process_extractemg: invalid -c group specification: '"
             << deferredGroupSpec << "'\n";
        return false;
    }
    if (args.groupChannels.empty()) {
        cerr << "process_extractemg: -c yielded no groups\n";
        return false;
    }

    // Default group IDs to 1..nGroups when -i was not given.
    if (args.groupIds.empty()) {
        args.groupIds.resize(args.groupChannels.size());
        for (size_t g = 0; g < args.groupChannels.size(); ++g)
            args.groupIds[g] = (int)(g + 1);
    } else if (args.groupIds.size() != args.groupChannels.size()) {
        cerr << "process_extractemg: -i has " << args.groupIds.size()
             << " IDs but -c has " << args.groupChannels.size()
             << " groups\n";
        return false;
    }

    // Check group-channel disjointness: each channel may belong to at most
    // one group.  If two probes claimed the same channel they would both
    // try to subtract their EMG component into the same column of the
    // cleaned dat, which would compound rather than reduce.
    {
        std::vector<int> owner((size_t)args.nChannels, -1);
        for (size_t g = 0; g < args.groupChannels.size(); ++g) {
            for (int c : args.groupChannels[g]) {
                if (owner[(size_t)c] >= 0) {
                    cerr << "process_extractemg: channel " << c
                         << " appears in both group " << owner[(size_t)c]
                         << " (id=" << args.groupIds[(size_t)owner[(size_t)c]]
                         << ") and group " << g
                         << " (id=" << args.groupIds[g]
                         << ").  Each channel may only be claimed by one"
                            " probe; check the wrapper's per-probe channel"
                            " gathering against the session YAML.\n";
                    return false;
                }
                owner[(size_t)c] = (int)g;
            }
        }
    }

    // The trace's high-pass: the identification band unless given; 0 keeps
    // the full band.
    if (args.traceHpFreq < 0.0) args.traceHpFreq = args.hpFreq;
    if (args.traceHpFreq > 0.0 && args.traceHpFreq >= 0.5 * args.samplingRate) {
        cerr << "process_extractemg: -H " << args.traceHpFreq
             << " Hz is not below half the sampling rate\n";
        return false;
    }

    // Sanity-default the derived parameters
    if (args.refractorySamples <= 0)
        args.refractorySamples = (int)std::round(args.envelopeWindowMs * 1e-3 * args.samplingRate);
    if (args.refractorySamples < 1) args.refractorySamples = 1;
    if (args.peakSearchLength  <= 0) args.peakSearchLength = args.refractorySamples;
    if (args.downsample        <= 0) args.downsample = 1;
    if (args.spikeLength       <= 0) args.spikeLength = 32;
    if (args.peakSampleIndex   <  0 || args.peakSampleIndex >= args.spikeLength)
        args.peakSampleIndex = args.spikeLength / 2;
    if (args.chunkSamples      <  4096) args.chunkSamples = 4096;

    return true;
}

// =============================================================================
//  Helpers
// =============================================================================

// Seconds since t0, for the -v timing lines.
static double secondsSince(std::chrono::steady_clock::time_point t0)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

static int64_t fileSizeBytes(const string &path)
{
    return neurosuite::core::fileSize64(path);   // -1 on error; 64-bit on Windows too
}

// median of |x| in-place destructive copy
static double medianAbs(const vector<double> &x)
{
    if (x.empty()) return 0.0;
    vector<double> tmp(x.size());
    for (size_t i = 0; i < x.size(); ++i) tmp[i] = std::fabs(x[i]);
    std::nth_element(tmp.begin(), tmp.begin() + tmp.size() / 2, tmp.end());
    return tmp[tmp.size() / 2];
}

// Boxcar smoothing of |signal|, in-place into dst (same length).  The
// float input is widened per sample, exactly as a double copy of it would
// be, without holding that copy (8 bytes per sample per probe).
static void boxcarAbs(const vector<float>  &signal,
                      int                   windowSamples,
                      vector<double>       &dst)
{
    const size_t n = signal.size();
    dst.assign(n, 0.0);
    if (n == 0 || windowSamples < 1) return;

    const int half = windowSamples / 2;
    double    acc  = 0.0;
    int       cnt  = 0;

    // Prime accumulator on [0, half)
    for (int i = 0; i < half && (size_t)i < n; ++i) { acc += std::fabs((double)signal[(size_t)i]); ++cnt; }

    for (size_t i = 0; i < n; ++i) {
        // Add right-edge sample
        const ptrdiff_t addIdx = (ptrdiff_t)i + half;
        if (addIdx >= 0 && (size_t)addIdx < n) { acc += std::fabs((double)signal[(size_t)addIdx]); ++cnt; }
        // Drop left-edge sample
        const ptrdiff_t dropIdx = (ptrdiff_t)i - half - 1;
        if (dropIdx >= 0 && (size_t)dropIdx < n) { acc -= std::fabs((double)signal[(size_t)dropIdx]); --cnt; }
        dst[i] = (cnt > 0) ? acc / (double)cnt : 0.0;
    }
}

// =============================================================================
//  Pass 1 — identify EMG component via FastICA on HP-filtered subsample
// =============================================================================
//
// 1.  Read up to noiseDurationSec seconds of the dat starting at
//     noiseStartSec.  Per-channel mean is removed.
// 2.  4-th order Butterworth high-pass at hpFreq is applied to each
//     group channel.  After a brief startup transient, every
//     `downsample`-th sample is kept.
// 3.  The kept samples form an N × nch sample-major matrix; FastICA
//     pow3 is run on it (faithful port of fpica.m): by default one
//     component, started from the direction of a source equal on every
//     channel, kept when its loading is within cos 0.8 of uniform; else
//     (or --ica-search all) the deflation search.
// 4.  The "EMG" component is the column k of A maximising the
//     uniformity score |sum( A[:, k] / ||A[:, k]|| )|, exactly as in
//     EMG_rm_long.m line 259 (the one component, after the uniform
//     start).  Loading As = A[:, k]; unmixing Ws = W[k, :].
// 5.  Threshold for event detection is computed on the same
//     subsample by projecting the un-filtered, de-meaned data onto
//     Ws and taking 1.4826 * thresholdFactor * MAD(|EMG_au|).  Only
//     -H 0 keeps it: otherwise Pass 2 replaces it with the same
//     statistic of the high-passed full-rate trace.
//
// Notes
// -----
// - This is the single-stage analog of EMG_rm_long's 'hw' mode.  The
//   second-stage refinement (FastICA on Wh-projected wide-band data) is
//   omitted; in practice the EMG component is dominant enough in the
//   high band that picking it from the single-stage result is reliable.
// - Returns false on hard failure (non-convergence of all components,
//   degenerate covariance, file errors).  On success populates
//   model.{loading, unmixing, uniformityScore, eigenvalueRatio,
//          threshold, medianEmgEnvelope, nIcaSweeps, converged}.
// =============================================================================

// The identification window in samples, clipped to the file: [start, start + dur).
// dur <= 0 when it lies outside the file.
static void idWindow(const EmgArgs &args, int64_t totalSamples,
                     int64_t &startSamp, int64_t &durSamp)
{
    startSamp = (int64_t)std::round(args.noiseStartSec * args.samplingRate);
    durSamp   = (int64_t)std::round(args.noiseDurationSec * args.samplingRate);
    if (startSamp < 0) startSamp = 0;
    if (startSamp + durSamp > totalSamples) durSamp = totalSamples - startSamp;
}

// Zero-phase 4th-order Butterworth high-pass of a trace, in place: a forward
// pass, then a backward one (filtfilt — the magnitude squared, no phase
// shift, so the subtracted EMG lines up with the EMG in the recording; a
// one-way filter shifts the phase near the cutoff and left most of the EMG
// in).  Each pass first removes the value it starts from, so an offset in
// the trace makes no start-up step.
static void zeroPhaseHighPass(vector<float> &y, double cutoffHz, double sampleRateHz)
{
    if (y.empty()) return;
    Butter4HP f;
    f.design(cutoffHz, sampleRateHz);
    const double first = y.front();
    for (float &v : y) v = (float)f.step((double)v - first);
    f.reset();
    const double last = y.back();
    for (size_t i = y.size(); i-- > 0;) y[i] = (float)f.step((double)y[i] - last);
}

// Progress of one group's identification, 0..1: the two reads of the ID
// window take the first half, the FastICA components the second.
using ProgressFn = std::function<void(double)>;

static bool identifyComponent(const EmgArgs    &args,
                              FILE             *fdat,
                              int64_t           totalSamples,
                              const vector<int>&groupChans,
                              GroupModel       &model,
                              Pow3Kernel       *pow3Kernel,
                              const ProgressFn &onProgress = {})
{
    auto report = [&](double f) { if (onProgress) onProgress(f); };
    const int nch = (int)groupChans.size();
    if (nch < 2) {
        cerr << "process_extractemg: group has < 2 channels; cannot run FastICA\n";
        return false;
    }

    int64_t startSamp = 0, durSamp = 0;
    idWindow(args, totalSamples, startSamp, durSamp);
    if (durSamp <= 0) {
        cerr << "process_extractemg: ID window outside file\n";
        return false;
    }

    if (args.verbose) {
        cout << "  PASS 1 (identification): start=" << startSamp
             << " dur=" << durSamp
             << " (downsample=" << args.downsample
             << ", hpFreq=" << args.hpFreq << " Hz)\n";
    }

    // -----------------------------------------------------------------
    //  1a — per-channel mean over the ID window
    // -----------------------------------------------------------------
    vector<double> chanSum(nch, 0.0);
    {
        if (neurosuite::core::fseek64(fdat, startSamp * args.nChannels * (std::int64_t)sizeof(int16_t),
                   SEEK_SET) != 0) {
            cerr << "process_extractemg: seek failed (1a): "
                 << std::strerror(errno) << "\n";
            return false;
        }
        const int64_t bufSamp = std::min<int64_t>(durSamp,
                                  (int64_t)std::round(10.0 * args.samplingRate));
        vector<int16_t> raw((size_t)bufSamp * args.nChannels);
        int64_t soFar = 0, nKept = 0;
        while (soFar < durSamp) {
            const int64_t want = std::min(bufSamp, durSamp - soFar);
            const size_t  got  = std::fread(raw.data(), sizeof(int16_t),
                                            (size_t)(want * args.nChannels), fdat);
            const int64_t gotN = (int64_t)(got / args.nChannels);
            if (gotN <= 0) break;
            for (int64_t t = 0; t < gotN; ++t) {
                const int16_t *row = raw.data() + (size_t)t * args.nChannels;
                for (int c = 0; c < nch; ++c)
                    chanSum[(size_t)c] += (double)row[groupChans[(size_t)c]];
            }
            nKept += gotN;
            soFar += gotN;
            report(0.25 * (double)soFar / (double)durSamp);
        }
        if (nKept == 0) {
            cerr << "process_extractemg: empty ID window\n";
            return false;
        }
        for (int c = 0; c < nch; ++c)
            chanSum[(size_t)c] /= (double)nKept;
    }

    // Stash mean into the model for the caller (Pass 2 will use it as the
    // centring vector when projecting through Ws / subtracting through As).
    model.channelMean = chanSum;

    if (args.verbose) {
        cout << "    per-channel mean :";
        for (int c = 0; c < nch; ++c) cout << ' ' << chanSum[(size_t)c];
        cout << '\n';
    }

    // -----------------------------------------------------------------
    //  1b — collect HP-filtered + de-meaned subsample for FastICA
    //
    //  Layout: hpData is sample-major, hpData[t * nch + c].
    //  We also stash the un-filtered de-meaned values (dmData, same
    //  layout) because the threshold is computed from |EMG_au| on
    //  the un-filtered raw projection (MATLAB EMG_rm_long line 262).
    // -----------------------------------------------------------------
    vector<Butter4HP> filt((size_t)nch);
    for (int c = 0; c < nch; ++c)
        filt[(size_t)c].design(args.hpFreq, args.samplingRate);

    // settling transient: a few biquad time constants of the high-pass
    const int64_t settleSamp = (int64_t)(4.0 / args.hpFreq * args.samplingRate);

    // Cap the kept-sample count to keep memory in line for very long
    // recordings.  At nch=32, 1M samples × 8 B × 2 buffers = 512 MB.
    const int64_t maxKeep = std::min<int64_t>(
        durSamp / std::max(args.downsample, 1) + 1,
        (int64_t)1'000'000);

    vector<double> hpData;  hpData.reserve((size_t)maxKeep * nch);
    vector<double> dmData;  dmData.reserve((size_t)maxKeep * nch);

    {
        if (neurosuite::core::fseek64(fdat, startSamp * args.nChannels * (std::int64_t)sizeof(int16_t),
                   SEEK_SET) != 0) {
            cerr << "process_extractemg: seek failed (1b): "
                 << std::strerror(errno) << "\n";
            return false;
        }
        const int64_t bufSamp = std::min<int64_t>(durSamp,
                                  (int64_t)std::round(10.0 * args.samplingRate));
        vector<int16_t> raw((size_t)bufSamp * args.nChannels);
        int64_t soFar = 0, globalSamp = 0;

        while (soFar < durSamp) {
            const int64_t want = std::min(bufSamp, durSamp - soFar);
            const size_t  got  = std::fread(raw.data(), sizeof(int16_t),
                                            (size_t)(want * args.nChannels), fdat);
            const int64_t gotN = (int64_t)(got / args.nChannels);
            if (gotN <= 0) break;
            for (int64_t t = 0; t < gotN; ++t) {
                const int16_t *row = raw.data() + (size_t)t * args.nChannels;
                for (int c = 0; c < nch; ++c) {
                    const double dm = (double)row[groupChans[(size_t)c]]
                                    - chanSum[(size_t)c];
                    const double hp = filt[(size_t)c].step(dm);

                    if (globalSamp >= settleSamp
                        && (globalSamp % args.downsample) == 0
                        && (int64_t)hpData.size() / nch < maxKeep) {
                        hpData.push_back(hp);
                        dmData.push_back(dm);
                    }
                }
                ++globalSamp;
            }
            soFar += gotN;
            report(0.25 + 0.25 * (double)soFar / (double)durSamp);
        }
    }

    const int N = (int)(hpData.size() / nch);
    if (N < nch * 4) {
        cerr << "process_extractemg: insufficient subsample (" << N
             << " samples for nch=" << nch << ")\n";
        return false;
    }

    // -----------------------------------------------------------------
    //  1c — FastICA
    // -----------------------------------------------------------------
    // numOfIC default per labbox: max(round(0.8*nch), min(16, nch))
    int K = std::max((int)std::round(0.8 * nch), std::min(16, nch));
    if (K > nch) K = nch;
    if (K < 1)   K = 1;

    vector<double> Amat;   // nch × K, column-major
    vector<double> Wmat;   // K × nch, row-major
    int icaIter = 0, icaAcc = 0;
    bool icaOk = false;

    // Use a deterministic seed derived from the group's first channel
    // index so reruns of the same session reproduce.
    const uint64_t seed = 0x5eed1234ull
                        ^ (uint64_t)groupChans.front()
                        ^ ((uint64_t)nch << 32);
    const auto icaStart = std::chrono::steady_clock::now();

    // Only the EMG component is used, and it is the one equal on every
    // channel; FastICA started from that direction converges to it in a few
    // iterations (3 on a synthetic recording, against 6071 for the full
    // search, which also spends its iterations on Gaussian components that
    // never converge).  It is kept when it converged and its loading is
    // within cos kUniformAccept of the uniform vector; else the full search
    // runs and picks the most uniform component, as before.
    const double kUniformAccept = 0.8;
    bool searchAll = args.icaSearchAll;
    model.icaSearch = searchAll ? "all" : "uniform";
    if (!searchAll) {
        const vector<double> uniform((size_t)nch, 1.0);
        int it1 = 0, acc1 = 0;
        const bool ok1 = fastIcaDeflationPow3(hpData, nch, N, 1, Amat, Wmat, it1, acc1,
                                              1e-4, 1000, 0, seed, pow3Kernel, {}, &uniform);
        icaIter += it1;
        double cosUniform = 0.0;
        if (ok1 && acc1 == 1) {
            double n2 = 0.0, sum = 0.0;
            for (int c = 0; c < nch; ++c) { n2 += Amat[(size_t)c] * Amat[(size_t)c]; sum += Amat[(size_t)c]; }
            if (n2 > 0.0) cosUniform = std::fabs(sum) / std::sqrt(n2 * nch);
        }
        if (ok1 && acc1 == 1 && cosUniform >= kUniformAccept) {
            icaOk  = true;
            icaAcc = 1;
            K      = 1;
            report(1.0);
        } else {
            if (args.verbose) {
                #pragma omp critical
                cout << "    uniform start " << (ok1 ? "converged" : "did not converge")
                     << " (cos with uniform " << cosUniform << " < " << kUniformAccept
                     << " or no component); running the full search\n";
            }
            searchAll = true;
            model.icaSearch = "all (uniform start rejected)";
            if (pow3Kernel) pow3Kernel->destroy();    // prepare() allocates again
        }
    }
    if (searchAll) {
        int itAll = 0;
        icaOk = fastIcaDeflationPow3(hpData, nch, N, K,
                                     Amat, Wmat,
                                     itAll, icaAcc,
                                     /*epsilon*/      1e-4,
                                     /*maxIter*/      1000,
                                     /*failureLimit*/ 5,
                                     seed,
                                     pow3Kernel,
                                     [&](double f) { report(0.5 + 0.5 * f); });
        icaIter += itAll;
    }
    const double icaSeconds = secondsSince(icaStart);

    if (icaAcc == 0) {
        cerr << "process_extractemg: FastICA produced no components\n";
        return false;
    }
    if (!icaOk) {
        cerr << "process_extractemg: FastICA accepted only " << icaAcc
             << " of " << K << " components — proceeding with what we got\n";
    }

    model.nIcaSweeps = icaIter;
    model.converged  = icaOk;

    // -----------------------------------------------------------------
    //  1d — pick the EMG component (max |sum(A[:,k]/||A[:,k]||)|)
    // -----------------------------------------------------------------
    int    bestK    = 0;
    double bestUni  = -1.0;
    for (int k = 0; k < icaAcc; ++k) {
        double n2 = 0.0;
        for (int c = 0; c < nch; ++c) {
            const double v = Amat[(size_t)c + (size_t)nch * k];
            n2 += v * v;
        }
        const double n = std::sqrt(n2);
        if (n <= 0.0) continue;
        double s = 0.0;
        for (int c = 0; c < nch; ++c)
            s += Amat[(size_t)c + (size_t)nch * k] / n;
        const double uni = std::fabs(s);
        if (uni > bestUni) { bestUni = uni; bestK = k; }
    }
    model.uniformityScore = bestUni;

    model.loading.assign(nch, 0.0);
    model.unmixing.assign(nch, 0.0);
    {
        double n2 = 0.0;
        for (int c = 0; c < nch; ++c) {
            const double v = Amat[(size_t)c + (size_t)nch * bestK];
            model.loading[(size_t)c] = v;
            n2 += v * v;
        }
        // sign convention: bias toward sum(loading) > 0 so different
        // FastICA seeds give the same canonical EMG vector
        double sumLoad = 0.0;
        for (int c = 0; c < nch; ++c) sumLoad += model.loading[(size_t)c];
        if (sumLoad < 0.0) {
            for (int c = 0; c < nch; ++c) model.loading[(size_t)c] = -model.loading[(size_t)c];
            for (int c = 0; c < nch; ++c)
                model.unmixing[(size_t)c] = -Wmat[(size_t)bestK * nch + c];
        } else {
            for (int c = 0; c < nch; ++c)
                model.unmixing[(size_t)c] = Wmat[(size_t)bestK * nch + c];
        }
        (void)n2;
    }

    // Diagnostic: ratio of leading covariance eigenvalue to the sum.
    // Recompute spatial cov from hpData (this is cheap — same data
    // we just used for FastICA).
    {
        vector<double> Ccov((size_t)nch * nch, 0.0);
        for (int t = 0; t < N; ++t) {
            const double *row = hpData.data() + (size_t)t * nch;
            for (int i = 0; i < nch; ++i)
                for (int j = i; j < nch; ++j)
                    Ccov[(size_t)i * nch + j] += row[i] * row[j];
        }
        for (int i = 0; i < nch; ++i)
            for (int j = i; j < nch; ++j) {
                Ccov[(size_t)i * nch + j] /= (double)N;
                Ccov[(size_t)j * nch + i] = Ccov[(size_t)i * nch + j];
            }
        vector<double> ev, evV;
        if (jacobiEigenSym(Ccov, nch, ev, evV, 200)) {
            double leadAbs = 0.0, sumAbs = 0.0;
            for (double v : ev) {
                const double av = std::fabs(v);
                sumAbs += av;
                if (av > leadAbs) leadAbs = av;
            }
            model.eigenvalueRatio = (sumAbs > 0.0) ? leadAbs / sumAbs : 0.0;
        }
    }

    // -----------------------------------------------------------------
    //  1e — threshold from |EMG_au| on the un-filtered subsample (kept
    //       with -H 0 only; Pass 2 sets it from the high-passed trace)
    //         EMG_au[t] = dot( dmData[t, :], unmixing )
    // -----------------------------------------------------------------
    vector<double> emgAu((size_t)N, 0.0);
    for (int t = 0; t < N; ++t) {
        const double *row = dmData.data() + (size_t)t * nch;
        double s = 0.0;
        for (int c = 0; c < nch; ++c) s += row[c] * model.unmixing[(size_t)c];
        emgAu[(size_t)t] = s;
    }
    const double mad   = medianAbs(emgAu);
    const double sigma = 1.4826 * mad;
    model.threshold         = args.thresholdFactor * sigma;
    model.medianEmgEnvelope = mad;

    if (args.verbose) {
        cout << "    K (numOfIC)               = " << K
             <<       " (accepted " << icaAcc << ", "
             << (icaOk ? "converged" : "partial") << ")\n"
             << "    FastICA total iterations  = " << icaIter << "\n"
             << "    FastICA time              = " << icaSeconds << " s ("
             <<       (icaIter > 0 ? 1e3 * icaSeconds / icaIter : 0.0)
             <<       " ms per iteration, N = " << N << ")\n"
             << "    EMG component index       = " << bestK
             <<       " (uniformity = " << bestUni << ")\n"
             << "    cov-eig leading / total   = " << model.eigenvalueRatio << "\n"
             << "    median |EMG_au|           = " << mad << "\n"
             << "    threshold (factor·σ_MAD)  = " << model.threshold
             <<       (args.traceHpFreq > 0.0 ? " (full band; replaced in Pass 2)" : "") << "\n"
             << "    loading As :";
        for (int c = 0; c < nch; ++c) cout << ' ' << model.loading[(size_t)c];
        cout << "\n    unmixing Ws :";
        for (int c = 0; c < nch; ++c) cout << ' ' << model.unmixing[(size_t)c];
        cout << "\n";
    }
    return true;
}

// =============================================================================
//  Pass 2 — the EMG trace, its high-pass, and the streaming removal
// =============================================================================
//
// 2a  the EMG trace of every group, kept in RAM as float for the whole
//     session: robust (the default, see robustTrace() below), or with
//     --trace projection EMG_au[t] = (x[t,:] - mu) · Ws;
// 2b  set the event threshold from the trace over the identification
//     window, after high-passing the projection at traceHpFreq, zero-phase
//     (in place; the robust trace is made of high-passed channels);
// 2c  write the .emg.N traces, and stream the .dat a second time to write
//     clean[t,c] = raw[t,c] - As[c] · EMG_au[t] for the groups whose
//     loading is flat (cos(As, 1) >= minFlatness); the others are copied.
//
// The component is found on high-passed data; its unmixing row also picks
// up some of the lower-frequency signal (the LFP).  Subtracting the
// full-band trace took that out of the cleaned recording along with the
// EMG, and its envelope buried the EMG bursts under it.  With traceHpFreq
// 0 the trace stays full band (and the projection's threshold comes from
// the identification pass, as before).
// =============================================================================

// EMG_au[t] of one group for one row of the .dat, in double.
static inline double projectRow(const int16_t *row, const GroupRuntime &r)
{
    const auto &chans = r.channels;
    const auto &Ws    = r.model.unmixing;
    const auto &mu    = r.chanMean;
    double s = 0.0;
    for (size_t c = 0; c < chans.size(); ++c)
        s += ((double)row[chans[c]] - mu[c]) * Ws[c];
    return s;
}

// -----------------------------------------------------------------------------
//  The robust trace (--trace robust, the default)
// -----------------------------------------------------------------------------
// The projection (x - mu) · Ws is a weighted sum over the channels, so a
// spike on a few of them is in it, and As · EMG_au then subtracts a scaled
// copy of that spike from every channel of the group.  The EMG is what all
// the channels share in proportion to the loading:
//     r[t,c] = xh[t,c] / As[c],   xh = the channel, de-meaned and high-passed
// The robust trace is, per sample, the mean of r[t,c] over the channels
// within kClipSd robust SDs of the channels' median at that sample (the
// median itself when there is none): a spike puts its channels far from
// the median, so it is left out instead of entering the trace.  A channel's
// SD is 1.4826 × the median of |r[t,c] - median over c| over the
// identification window (at most kSdSamples samples of it, evenly spaced).
// Channels whose |As| is under kMinLoadingFraction of the group's median
// |As| are left out of the estimate (there r is mostly noise divided by a
// small number); the trace is still subtracted from them, scaled by As.
//
// The high-pass is zero-phase per channel, per segment of kSegment samples
// (8 margins when that is longer) with a margin of 10 / traceHpFreq s read on
// each side: the filter's slowest pole (Q 1.31) decays by e^-24 over it, so
// the segments join without a seam.  The segments are set by the sampling
// rate and the cutoff, not by -k, so the outputs do not depend on the chunk
// size.  With traceHpFreq 0 there is no filter and no margin.
static constexpr double  kClipSd             = 3.0;
static constexpr double  kMinLoadingFraction = 0.25;
static constexpr int64_t kSegment            = int64_t{1} << 15;
static constexpr int64_t kSdSamples          = 100000;

struct SegmentPlan {
    int64_t length = 0;   // samples per segment
    int64_t margin = 0;   // samples read on each side for the high-pass
    int64_t count  = 0;   // segments in the file
};

static SegmentPlan segmentPlan(const EmgArgs &args, int64_t totalSamples)
{
    SegmentPlan p;
    p.margin = args.traceHpFreq > 0.0
        ? static_cast<int64_t>(std::ceil(10.0 * args.samplingRate / args.traceHpFreq)) : 0;
    p.length = std::max<int64_t>(kSegment, 8 * p.margin);
    p.count  = (totalSamples + p.length - 1) / p.length;
    return p;
}

// The channels the robust trace is taken over: |As| at least
// kMinLoadingFraction of the median |As| (all the nonzero ones if that
// leaves none).
static vector<size_t> estimateChannels(const vector<double> &loading)
{
    vector<double> mag(loading.size());
    for (size_t c = 0; c < loading.size(); ++c) mag[c] = std::fabs(loading[c]);
    vector<double> sorted = mag;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<ptrdiff_t>(sorted.size() / 2), sorted.end());
    const double floor = kMinLoadingFraction * (sorted.empty() ? 0.0 : sorted[sorted.size() / 2]);
    vector<size_t> used;
    for (size_t c = 0; c < mag.size(); ++c)
        if (mag[c] > 0.0 && mag[c] >= floor) used.push_back(c);
    return used;
}

// The median of the nu values v[0], v[stride], ... (scratch holds a copy).
static double channelMedian(const float *v, size_t stride, size_t nu, vector<double> &scratch)
{
    scratch.resize(nu);
    for (size_t u = 0; u < nu; ++u) scratch[u] = static_cast<double>(v[u * stride]);
    const auto mid = scratch.begin() + static_cast<ptrdiff_t>(nu / 2);
    std::nth_element(scratch.begin(), mid, scratch.end());
    double med = *mid;
    if (nu % 2 == 0) med = 0.5 * (med + *std::max_element(scratch.begin(), mid));
    return med;
}

// The robust trace at one sample, from the ratios v[0], v[stride], ...
static double clippedMean(const float *v, size_t stride, size_t nu, const vector<double> &sd,
                          vector<double> &scratch)
{
    const double med = channelMedian(v, stride, nu, scratch);
    double sum = 0.0;
    size_t kept = 0;
    for (size_t u = 0; u < nu; ++u) {
        const double r = static_cast<double>(v[u * stride]);
        if (std::fabs(r - med) <= kClipSd * sd[u]) { sum += r; ++kept; }
    }
    return kept ? sum / static_cast<double>(kept) : med;
}

// Runs work(g, s0, s1, ratio, stride, scratch) for every group g and every
// segment [s0, s1) of segments [segA, segB): ratio[u * stride + i] is
// r[s0 + i, channels[used[u]]].  The .dat is read in batches of about -k
// samples, margins included; the (group, segment) pairs of a batch run in
// parallel, each with buffers of its own.
template <class Work>
static bool forEachSegment(const EmgArgs &args, FILE *fdat, int64_t totalSamples,
                           const vector<GroupRuntime> &runtime, const SegmentPlan &plan,
                           int64_t segA, int64_t segB, Work &&work,
                           const std::function<void(int64_t)> &done)
{
    Butter4HP proto;
    const bool filtered = args.traceHpFreq > 0.0;
    if (filtered) proto.design(args.traceHpFreq, args.samplingRate);
    const int64_t perBatch = std::max<int64_t>(1, args.chunkSamples / plan.length);
    const size_t  nCh      = static_cast<size_t>(args.nChannels);
    vector<int16_t> buf;
    for (int64_t b0 = segA; b0 < segB; b0 += perBatch) {
        const int64_t b1 = std::min(segB, b0 + perBatch);
        const int64_t r0 = std::max<int64_t>(0, b0 * plan.length - plan.margin);
        const int64_t r1 = std::min(totalSamples, b1 * plan.length + plan.margin);
        buf.resize(static_cast<size_t>(r1 - r0) * nCh);
        if (neurosuite::core::fseek64(fdat, r0 * args.nChannels * static_cast<int64_t>(sizeof(int16_t)),
                                      SEEK_SET) != 0
            || std::fread(buf.data(), sizeof(int16_t), buf.size(), fdat) != buf.size()) {
            cerr << "process_extractemg: reading samples " << r0 << ".." << r1
                 << " of the .dat failed\n";
            return false;
        }
        const int nTasks = static_cast<int>((b1 - b0) * static_cast<int64_t>(runtime.size()));
        #pragma omp parallel for schedule(dynamic, 1)
        for (int task = 0; task < nTasks; ++task) {
            const GroupRuntime &r = runtime[static_cast<size_t>(task) % runtime.size()];
            const size_t  g   = static_cast<size_t>(task) % runtime.size();
            const int64_t seg = b0 + task / static_cast<int64_t>(runtime.size());
            const int64_t s0  = seg * plan.length;
            const int64_t s1  = std::min(totalSamples, s0 + plan.length);
            const int64_t w0  = std::max<int64_t>(0, s0 - plan.margin);
            const int64_t w1  = std::min(totalSamples, s1 + plan.margin);
            const size_t  wn  = static_cast<size_t>(w1 - w0);
            const size_t  nu  = r.used.size();
            // Channel-major: the rows are read once, each channel is filtered in place.
            vector<float> x(nu * wn);
            const int16_t *rows = buf.data() + static_cast<size_t>(w0 - r0) * nCh;
            for (size_t i = 0; i < wn; ++i)
                for (size_t u = 0; u < nu; ++u) {
                    const size_t k = r.used[u];
                    x[u * wn + i] = static_cast<float>(
                        static_cast<double>(rows[i * nCh + static_cast<size_t>(r.channels[k])])
                        - r.chanMean[k]);
                }
            const size_t off = static_cast<size_t>(s0 - w0);
            for (size_t u = 0; u < nu; ++u) {
                float *y = x.data() + u * wn;
                if (filtered) {
                    // As zeroPhaseHighPass(): forward, then backward, each
                    // from the value it starts at.
                    Butter4HP f = proto;
                    const double first = y[0];
                    for (size_t i = 0; i < wn; ++i)
                        y[i] = static_cast<float>(f.step(static_cast<double>(y[i]) - first));
                    f.reset();
                    const double last = y[wn - 1];
                    for (size_t i = wn; i-- > 0;)
                        y[i] = static_cast<float>(f.step(static_cast<double>(y[i]) - last));
                }
                const double inv = 1.0 / r.model.loading[r.used[u]];
                for (size_t i = off; i < off + static_cast<size_t>(s1 - s0); ++i)
                    y[i] = static_cast<float>(static_cast<double>(y[i]) * inv);
            }
            vector<double> scratch;
            work(g, s0, s1, x.data() + off, wn, scratch);
        }
        done(std::min(totalSamples, b1 * plan.length));
    }
    return true;
}

// The robust trace of every group into emgAu: the channels' SDs from the
// identification window first, then every segment of the file.
static bool robustTrace(const EmgArgs &args, FILE *fdat, int64_t totalSamples,
                        vector<GroupRuntime> &runtime, BlockProgress &prog)
{
    const SegmentPlan plan = segmentPlan(args, totalSamples);
    int64_t idStart = 0, idDur = 0;
    idWindow(args, totalSamples, idStart, idDur);
    if (idDur <= 0) { idStart = 0; idDur = totalSamples; }
    const int64_t stride = std::max<int64_t>(1, idDur / kSdSamples);
    const int64_t segA   = idStart / plan.length;
    const int64_t segB   = (idStart + idDur + plan.length - 1) / plan.length;
    const size_t  nSeg   = static_cast<size_t>(segB - segA);

    for (auto &r : runtime) {
        r.used = estimateChannels(r.model.loading);
        r.robustSd.assign(r.used.size(), 0.0);
    }
    // |r - median| at every stride-th sample of the window, per (group, segment),
    // row after row; merged in segment order, so the SDs do not depend on the
    // thread schedule.
    vector<vector<float>> dev(runtime.size() * nSeg);
    auto collect = [&](size_t g, int64_t s0, int64_t s1, const float *ratio, size_t rs,
                       vector<double> &scratch) {
        const size_t nu = runtime[g].used.size();
        vector<float> &out = dev[g * nSeg + static_cast<size_t>(s0 / plan.length - segA)];
        const int64_t a = std::max(s0, idStart), b = std::min(s1, idStart + idDur);
        int64_t t = a + (stride - (a - idStart) % stride) % stride;
        for (; t < b; t += stride) {
            const float *v = ratio + (t - s0);
            const double med = channelMedian(v, rs, nu, scratch);
            for (size_t u = 0; u < nu; ++u)
                out.push_back(static_cast<float>(std::fabs(static_cast<double>(v[u * rs]) - med)));
        }
    };
    if (!forEachSegment(args, fdat, totalSamples, runtime, plan, segA, segB, collect,
                        [](int64_t) {}))
        return false;
    for (size_t g = 0; g < runtime.size(); ++g) {
        GroupRuntime &r = runtime[g];
        const size_t nu = r.used.size();
        for (size_t u = 0; u < nu; ++u) {
            vector<double> col;
            for (size_t k = 0; k < nSeg; ++k) {
                const vector<float> &d = dev[g * nSeg + k];
                for (size_t i = u; i < d.size(); i += nu) col.push_back(static_cast<double>(d[i]));
            }
            r.robustSd[u] = 1.4826 * medianAbs(col);
        }
    }
    dev.clear();
    dev.shrink_to_fit();

    for (auto &r : runtime) r.emgAu.assign(static_cast<size_t>(totalSamples), 0.0f);
    auto trace = [&](size_t g, int64_t s0, int64_t s1, const float *ratio, size_t rs,
                     vector<double> &scratch) {
        GroupRuntime &r = runtime[g];
        for (int64_t t = s0; t < s1; ++t)
            r.emgAu[static_cast<size_t>(t)] = static_cast<float>(
                clippedMean(ratio + (t - s0), rs, r.used.size(), r.robustSd, scratch));
    };
    return forEachSegment(args, fdat, totalSamples, runtime, plan, 0, plan.count, trace,
                          [&](int64_t n) { prog.setPosition(n); });
}

static bool streamProcess(const EmgArgs        &args,
                          FILE                 *fdat,
                          int64_t               totalSamples,
                          vector<GroupRuntime> &runtime,
                          BlockProgress        &prog)
{
    if (args.verbose)
        cout << "  PASS 2 (streaming): " << totalSamples << " samples × "
             << args.nChannels << " channels, EMG trace high-pass "
             << args.traceHpFreq << " Hz" << (args.traceHpFreq > 0.0 ? "" : " (full band)")
             << "\n";

    const bool    highPass  = args.traceHpFreq > 0.0;
    const int64_t chunkSamp = args.chunkSamples;
    // The chunk is split over the threads by blocks of samples: every sample
    // writes only its own emgAu entries and its own row of the clean buffer
    // (the groups' channels are disjoint, enforced at parseArgs() time), so
    // every thread is busy whatever the number of probes.  The block count
    // is an int for OpenMP 2.0 (MSVC).
    const int64_t kStreamRows = 4096;
    vector<int16_t> bufRaw((size_t)chunkSamp * args.nChannels);

    // -------- 2a: the EMG trace of every group ----------------------------
    if (!args.traceProjection) {
        if (!robustTrace(args, fdat, totalSamples, runtime, prog)) return false;
    } else {
        for (auto &r : runtime) r.emgAu.assign((size_t)totalSamples, 0.0f);
        if (neurosuite::core::fseek64(fdat, 0, SEEK_SET) != 0) {
            cerr << "process_extractemg: seek failed: " << std::strerror(errno) << "\n";
            return false;
        }
        int64_t soFar = 0;
        while (soFar < totalSamples) {
            const int64_t want = std::min(chunkSamp, totalSamples - soFar);
            const size_t  got  = std::fread(bufRaw.data(), sizeof(int16_t),
                                            (size_t)(want * args.nChannels), fdat);
            const int64_t gotN = (int64_t)(got / args.nChannels);
            if (gotN <= 0) break;
            const int nBlocks = (int)((gotN + kStreamRows - 1) / kStreamRows);
            #pragma omp parallel for schedule(static)
            for (int bi = 0; bi < nBlocks; ++bi)
            for (size_t g = 0; g < runtime.size(); ++g) {
                float *au = runtime[g].emgAu.data() + soFar;
                const int64_t tEnd = std::min(gotN, (int64_t)(bi + 1) * kStreamRows);
                for (int64_t t = (int64_t)bi * kStreamRows; t < tEnd; ++t)
                    au[t] = (float)projectRow(bufRaw.data() + (size_t)t * args.nChannels, runtime[g]);
            }
            soFar += gotN;
            prog.setPosition(soFar);
        }
        if (soFar != totalSamples) {
            cerr << "process_extractemg: read " << soFar << " of " << totalSamples
                 << " samples of the .dat\n";
            return false;
        }
    }

    // -------- 2b: high-pass, and the threshold from the high-passed trace --
    // (the robust trace is high-passed already, channel by channel; its
    // threshold comes from it with -H 0 too)
    if (highPass || !args.traceProjection) {
        int64_t idStart = 0, idDur = 0;
        idWindow(args, totalSamples, idStart, idDur);
        #pragma omp parallel for schedule(dynamic, 1) if(runtime.size() > 1)
        for (int gi = 0; gi < (int)runtime.size(); ++gi) {
            GroupRuntime &r = runtime[(size_t)gi];
            if (args.traceProjection)
                zeroPhaseHighPass(r.emgAu, args.traceHpFreq, args.samplingRate);
            vector<double> idPart((size_t)std::max<int64_t>(idDur, 0));
            for (int64_t t = 0; t < idDur; ++t) idPart[(size_t)t] = r.emgAu[(size_t)(idStart + t)];
            const double med = medianAbs(idPart);
            r.model.medianEmgEnvelope = med;
            r.model.threshold         = args.thresholdFactor * 1.4826 * med;
        }
        if (args.verbose)
            for (size_t g = 0; g < runtime.size(); ++g)
                cout << "    group " << (g + 1) << ": median |EMG_au| = "
                     << runtime[g].model.medianEmgEnvelope << ", threshold = "
                     << runtime[g].model.threshold << "\n";
    }

    // -------- 2c: the .emg traces --------------------------------------------
    if (args.writeEmgTrace) {
        vector<int16_t> emgChunk((size_t)chunkSamp);
        for (size_t g = 0; g < runtime.size(); ++g) {
            std::ostringstream oss;
            oss << args.basename << ".emg." << args.groupIds[g];
            FILE *femg = std::fopen(oss.str().c_str(), "wb");
            if (!femg) {
                cerr << "process_extractemg: cannot open " << oss.str()
                     << " for write: " << std::strerror(errno) << "\n";
                return false;
            }
            bool ok = true;
            for (int64_t t0 = 0; ok && t0 < totalSamples; t0 += chunkSamp) {
                const int64_t n = std::min(chunkSamp, totalSamples - t0);
                const float *au = runtime[g].emgAu.data() + t0;
                for (int64_t t = 0; t < n; ++t) {
                    long iv = std::lrint((double)au[t]);
                    if (iv >  32767) iv =  32767;
                    if (iv < -32768) iv = -32768;
                    emgChunk[(size_t)t] = (int16_t)iv;
                }
                ok = std::fwrite(emgChunk.data(), sizeof(int16_t), (size_t)n, femg) == (size_t)n;
            }
            // The close is checked: a full disk shows at the close as often as at a write.
            if (!neurosuite::core::closeChecked(femg) || !ok) {
                cerr << "process_extractemg: writing " << oss.str() << " failed\n";
                return false;
            }
        }
    }

    // -------- 2c: the cleaned .dat (a second pass over the .dat) -------------
    if (!args.writeCleanDat) return true;
    const string p = args.basename + "-emgclean.dat";
    FILE *fclean = std::fopen(p.c_str(), "wb");
    if (!fclean) {
        cerr << "process_extractemg: cannot open " << p
             << " for write: " << std::strerror(errno) << "\n";
        return false;
    }
    if (neurosuite::core::fseek64(fdat, 0, SEEK_SET) != 0) {
        cerr << "process_extractemg: seek failed: " << std::strerror(errno) << "\n";
        std::fclose(fclean);
        return false;
    }
    vector<int16_t> bufClean((size_t)chunkSamp * args.nChannels, 0);
    int64_t soFar = 0;
    while (soFar < totalSamples) {
        const int64_t want = std::min(chunkSamp, totalSamples - soFar);
        const size_t  got  = std::fread(bufRaw.data(), sizeof(int16_t),
                                        (size_t)(want * args.nChannels), fdat);
        const int64_t gotN = (int64_t)(got / args.nChannels);
        if (gotN <= 0) break;
        // Channels outside every group pass through unchanged.
        std::memcpy(bufClean.data(), bufRaw.data(),
                    (size_t)gotN * args.nChannels * sizeof(int16_t));
        const int nBlocks = (int)((gotN + kStreamRows - 1) / kStreamRows);
        #pragma omp parallel for schedule(static)
        for (int bi = 0; bi < nBlocks; ++bi)
        for (size_t g = 0; g < runtime.size(); ++g) {
            if (!runtime[g].removes) continue;      // not flat: copied unchanged
            const auto &chans = runtime[g].channels;
            const auto &As    = runtime[g].model.loading;
            const float *au   = runtime[g].emgAu.data() + soFar;
            const int64_t tEnd = std::min(gotN, (int64_t)(bi + 1) * kStreamRows);
            for (int64_t t = (int64_t)bi * kStreamRows; t < tEnd; ++t) {
                const int16_t *row    = bufRaw.data()   + (size_t)t * args.nChannels;
                int16_t       *outRow = bufClean.data() + (size_t)t * args.nChannels;
                // The full-band projection is recomputed in double, as the
                // single pass did; else the trace is the float one.
                const double s = (highPass || !args.traceProjection)
                    ? (double)au[t] : projectRow(row, runtime[g]);
                // clean[t,c] = raw[t,c] - As[c] * EMG_au[t]  (the channel's DC stays)
                for (size_t c = 0; c < chans.size(); ++c) {
                    long iv = std::lrint((double)row[chans[c]] - s * As[c]);
                    if (iv >  32767) iv =  32767;
                    if (iv < -32768) iv = -32768;
                    outRow[chans[c]] = (int16_t)iv;
                }
            }
        }
        const size_t toWrite = (size_t)gotN * args.nChannels;
        if (std::fwrite(bufClean.data(), sizeof(int16_t), toWrite, fclean) != toWrite) {
            cerr << "process_extractemg: short write to clean dat\n";
            std::fclose(fclean);
            return false;
        }
        soFar += gotN;
        prog.setPosition(totalSamples + soFar);
    }
    if (!neurosuite::core::closeChecked(fclean)) {
        cerr << "process_extractemg: writing the clean dat failed\n";
        return false;
    }
    return true;
}

// =============================================================================
//  Event detection on the EMG envelope
// =============================================================================

static vector<int64_t> detectEvents(const EmgArgs    &args,
                                    const GroupModel &model,
                                    const vector<float> &emgAu)
{
    vector<int64_t> events;
    if (emgAu.empty() || model.threshold <= 0.0) return events;

    const int envSamp = std::max(1,
                                 (int)std::round(args.envelopeWindowMs * 1e-3
                                                 * args.samplingRate));

    // Smoothed |EMG_au| envelope
    vector<double> env;
    boxcarAbs(emgAu, envSamp, env);

    // Peaks above threshold separated by at least refractorySamples,
    // refined within a peakSearchLength window.
    const double thr   = model.threshold;
    const int64_t N     = (int64_t)env.size();
    const int64_t refr  = std::max(1, args.refractorySamples);
    const int64_t srch  = std::max(1, args.peakSearchLength);

    int64_t i = 0;
    int64_t lastPeak = -refr;
    while (i < N) {
        if (env[(size_t)i] >= thr && (i - lastPeak) >= refr) {
            // Find local max within [i, min(i+srch, N))
            int64_t end = std::min(i + srch, N);
            int64_t best = i;
            double  bestV = env[(size_t)i];
            for (int64_t j = i + 1; j < end; ++j) {
                if (env[(size_t)j] > bestV) { bestV = env[(size_t)j]; best = j; }
            }
            events.push_back(best);
            lastPeak = best;
            i = best + refr;
        } else {
            ++i;
        }
    }
    return events;
}

// =============================================================================
//  Pass 3 — waveform extraction (mmap-based, group-local channels)
// =============================================================================

static bool extractWaveforms(const EmgArgs         &args,
                             const string          &datPath,
                             int                    g,            // 1-based
                             const vector<int>     &chans,
                             const vector<int64_t> &events,
                             const string          &outSpkPath)
{
    if (events.empty()) {
        FILE *f = std::fopen(outSpkPath.c_str(), "wb");
        if (f) std::fclose(f);
        return true;
    }

    neurosuite::core::MappedFile dat;
    string mapError;
    if (!dat.open(datPath, &mapError)) {
        cerr << "process_extractemg: cannot map " << datPath << ": " << mapError << "\n";
        return false;
    }
    const int64_t fsize = dat.size();
    if (fsize <= 0) return false;
    const int16_t *raw = static_cast<const int16_t *>(dat.data());
    const int64_t nSampTotal = fsize / (args.nChannels * (int64_t)sizeof(int16_t));

    FILE *fout = std::fopen(outSpkPath.c_str(), "wb");
    if (!fout) {
        cerr << "process_extractemg: cannot open " << outSpkPath
             << " for write: " << std::strerror(errno) << "\n";
        return false;
    }

    const int W   = args.spikeLength;
    const int P   = args.peakSampleIndex;
    const int nch = (int)chans.size();
    vector<int16_t> wav((size_t)W * nch, 0);

    int64_t nWritten = 0;
    for (int64_t t : events) {
        const int64_t startT = t - P;
        // Bounds check; pad with zeros if event near file edge
        for (int s = 0; s < W; ++s) {
            const int64_t ts = startT + s;
            int16_t *outRow = wav.data() + (size_t)s * nch;
            if (ts >= 0 && ts < nSampTotal) {
                const int16_t *inRow = raw + (size_t)ts * args.nChannels;
                for (int c = 0; c < nch; ++c)
                    outRow[c] = inRow[chans[(size_t)c]];
            } else {
                for (int c = 0; c < nch; ++c) outRow[c] = 0;
            }
        }
        if (std::fwrite(wav.data(), sizeof(int16_t),
                        (size_t)W * nch, fout) != (size_t)W * nch) {
            cerr << "process_extractemg: short write of waveforms (group "
                 << g << ")\n";
            std::fclose(fout);
            return false;
        }
        ++nWritten;
    }

    if (!neurosuite::core::closeChecked(fout)) {
        cerr << "process_extractemg: writing " << outSpkPath << " failed\n";
        return false;
    }

    if (args.verbose)
        cout << "    waveforms written: " << nWritten << " → " << outSpkPath << "\n";

    return true;
}

// =============================================================================
//  main
// =============================================================================

// One group's record of the .emg.meta.yaml, bands method.
static void writeBandsRecord(std::ostream &f, const EmgArgs &args, size_t g, const GroupRuntime &r,
                             size_t nEvents)
{
    const BandsModel &m = r.bands;
    auto list = [&f](const char *key, const vector<double> &v) {
        f << key << "[";
        for (size_t i = 0; i < v.size(); ++i) f << (i ? ", " : "") << v[i];
        f << "]\n";
    };
    f << "  - id: " << args.groupIds[g] << "\n"
      << "    nEvents: " << nEvents << "\n"
      << "    removed: " << (r.removes && args.writeCleanDat ? "true" : "false") << "\n";
    if (!r.removes) f << "    notRemovedBecause: \"" << m.notRemovedBecause << "\"\n";
    f << "    flatness: " << r.flatness << "\n"
      << "    rankOne: " << m.rankOne << "\n"
      << "    windows: {all: " << m.windows << ", quiet: " << m.quietWindows << ", burst: "
      << m.burstWindows << "}\n"
      << "    bursts: {intervals: " << m.burstIntervals << ", seconds: "
      << static_cast<double>(m.burstSamples) / args.samplingRate << "}\n"
      << "    envelopeQuiet: " << m.envelopeQuiet << "\n"
      << "    threshold: " << r.model.threshold << "\n"
      << "    medianEnvelope: " << r.model.medianEmgEnvelope << "\n"
      << "    channels: [";
    for (size_t c = 0; c < r.channels.size(); ++c) f << (c ? ", " : "") << r.channels[c];
    f << "]\n";
    list("    channelMean: ", r.chanMean);
    list("    loading: ", m.loading);
    f << "    bands:\n";
    for (size_t b = 0; b < m.weights.size(); ++b) {
        const bool emg = static_cast<int>(b) >= m.emgFirst && static_cast<int>(b) <= m.emgLast;
        f << "      - band: [" << (b == 0 ? 0.0 : m.edges[b - 1]) << ", "
          << (b < m.edges.size() ? m.edges[b] : 0.5 * args.samplingRate) << "]\n"
          << "        emg: " << (emg ? "true" : "false") << "\n"
          << "        envelope: " << (m.inEnvelope[b] ? "true" : "false") << "\n"
          << "        quietPower: " << m.noise[b] << "\n"
          << "        burstExcess: " << m.excess[b] << "\n"
          << "        phi: " << m.phi[b] << "\n";
        list("        weights: ", m.weights[b]);
    }
}

// =============================================================================
//  The ica method: identification of every group, then the streaming pass
// =============================================================================
static bool icaPasses(const EmgArgs &args, const string &datPath, FILE *fdat, int64_t totalSamples,
                      vector<GroupRuntime> &runtime, BlockProgress &prog,
                      double &pass1Seconds, double &pass2Seconds)
{
    const size_t nGroups = runtime.size();

    // ICA: each group reports its own 0..1 fraction (threads in parallel);
    // the bar shows their sum.  BlockProgress is not thread-safe, hence the
    // critical section.
    const long long icaUnits = 1000;
    vector<double> icaFrac(nGroups, 0.0);
    prog.beginStage("ICA", icaUnits * (long long)nGroups);

    bool pass1Failed = false;
    int  pass1FailGroup = -1;

    // ----- backend selection ---------------------------------------------
    const IcaBackend wantedBackend = (IcaBackend)args.backend;
    const IcaBackend chosenBackend = icaPickBackend(wantedBackend);
    if (args.verbose) {
        cout << "FastICA backend: requested='" << icaBackendName(wantedBackend)
             << "', selected='" << icaBackendName(chosenBackend) << "'\n";
    }

    if (args.verbose) {
        cout << "Pass 1 — running FastICA per probe ("
             << runtime.size() << " group(s)";
#ifdef _OPENMP
        if (runtime.size() > 1)
            cout << ", parallel across probes via OpenMP";
        else
            cout << ", single probe — pow3 kernel parallelised internally";
#endif
        cout << ")\n";
    }

    // Threads: one per probe on the outer level (at most the thread count),
    // the rest shared out to each probe's pow3 step.  Before, nesting was
    // switched off, so P probes ran FastICA on P threads however many the
    // machine had (2 busy threads of 8 with two probes).
    int outerThreads = 1, innerThreads = 1;
#ifdef _OPENMP
    {
        const int maxThreads = std::max(1, omp_get_max_threads());
        outerThreads = std::max(1, std::min<int>((int)runtime.size(), maxThreads));
        innerThreads = std::max(1, maxThreads / outerThreads);
    }
#  if _OPENMP >= 200805
    omp_set_max_active_levels(2);
#  else
    omp_set_nested(1);              // OpenMP 2.0 (MSVC): no max_active_levels
#  endif
#endif
    if (args.verbose)
        cout << "Pass 1 threads: " << outerThreads << " probe(s) at a time × "
             << innerThreads << " per FastICA step\n";

    const auto pass1Start = std::chrono::steady_clock::now();
    #pragma omp parallel for schedule(dynamic, 1) num_threads(outerThreads) if(runtime.size() > 1)
    for (int gi = 0; gi < (int)runtime.size(); ++gi) {
        if (pass1Failed) continue;
        const size_t g = (size_t)gi;
#ifdef _OPENMP
        omp_set_num_threads(innerThreads);   // this probe's nested regions
#endif

        // One Pow3Kernel per OpenMP thread.  GPU kernels keep device
        // buffers (Z, w, newW, y) in their state, so they cannot be
        // shared across threads safely; we just allocate one per probe
        // here.  The factory falls through to Cpu if the backend is
        // unavailable.
        std::unique_ptr<Pow3Kernel> kernel = makePow3Kernel(chosenBackend);

        FILE *fdatThr = std::fopen(datPath.c_str(), "rb");
        if (!fdatThr) {
            #pragma omp critical
            {
                cerr << "process_extractemg: cannot open " << datPath
                     << " in thread for group " << g
                     << " (id=" << args.groupIds[g] << "): "
                     << std::strerror(errno) << "\n";
                if (!pass1Failed) { pass1Failed = true; pass1FailGroup = (int)g; }
            }
            continue;
        }

        if (args.verbose) {
            #pragma omp critical
            cout << "Group " << (g + 1)
                 << " (id=" << args.groupIds[g] << "):\n";
        }

        const bool ok = identifyComponent(args, fdatThr, totalSamples,
                                          runtime[g].channels,
                                          runtime[g].model,
                                          kernel.get(),
                                          [&](double f) {
            #pragma omp critical(emg_progress)
            {
                icaFrac[g] = f;
                double sum = 0.0;
                for (double x : icaFrac) sum += x;
                prog.setPosition((long long)(sum * icaUnits));
            }
        });
        std::fclose(fdatThr);
        kernel->destroy();      // release device buffers ASAP

        if (!ok) {
            #pragma omp critical
            { if (!pass1Failed) { pass1Failed = true; pass1FailGroup = (int)g; } }
            continue;
        }

        // chanMean is now provided by identifyComponent via model.channelMean.
        // Copy it into the group's runtime (Pass 2 reads it from there).
        runtime[g].chanMean = runtime[g].model.channelMean;
    }

    if (pass1Failed) {
        cerr << "process_extractemg: Pass 1 failed at group " << pass1FailGroup
             << " (id=" << args.groupIds[(size_t)pass1FailGroup] << ")\n";
        return false;
    }

    prog.endStage();
    pass1Seconds = secondsSince(pass1Start);

    // Only a flat component is subtracted: cos(As, 1) = |Σ As| / (√n ‖As‖).
    for (size_t g = 0; g < runtime.size(); ++g) {
        GroupRuntime &r = runtime[g];
        r.flatness = r.model.uniformityScore / std::sqrt(static_cast<double>(r.channels.size()));
        r.removes  = r.flatness >= args.minFlatness;
        if (!r.removes && args.writeCleanDat)
            cerr << "process_extractemg: group id " << args.groupIds[g]
                 << ": the EMG component is not flat (cos(loading, 1) = " << r.flatness
                 << " < " << args.minFlatness << "); its channels are copied unchanged\n";
    }

    // ------------------------------------------------------------------
    //  PASS 2 — streaming subtraction + EMG_au accumulation
    // ------------------------------------------------------------------
    const auto pass2Start = std::chrono::steady_clock::now();
    // Two passes over the .dat when the cleaned one is written (the trace, then the removal).
    prog.beginStage("CLEAN", args.writeCleanDat ? 2 * totalSamples : totalSamples);
    if (!streamProcess(args, fdat, totalSamples, runtime, prog)) return false;
    prog.endStage();
    pass2Seconds = secondsSince(pass2Start);
    return true;
}

int main(int argc, char **argv)
{
    EmgArgs args;
    if (!parseArgs(argc, argv, args)) return EXIT_FAILURE;

    const string datPath = args.basename + ".dat";
    const int64_t fsize  = fileSizeBytes(datPath);
    if (fsize < 0) {
        cerr << "process_extractemg: cannot stat " << datPath
             << ": " << std::strerror(errno) << "\n";
        return EXIT_FAILURE;
    }
    const int64_t totalSamples = fsize / (args.nChannels * (int64_t)sizeof(int16_t));
    if (fsize % (args.nChannels * (int64_t)sizeof(int16_t)) != 0) {
        cerr << "process_extractemg: " << datPath << " size " << fsize
             << " not a multiple of nChannels(" << args.nChannels
             << ") × 2 bytes\n";
        return EXIT_FAILURE;
    }

    if (args.verbose) {
        cout << programVersion << "\n"
             << "  basename     : " << args.basename << "\n"
             << "  dat          : " << datPath << " (" << fsize << " B, "
             << totalSamples << " samples)\n"
             << "  nChannels    : " << args.nChannels << "\n"
             << "  samplingRate : " << args.samplingRate << " Hz\n"
             << "  method       : " << (args.methodIca ? "ica" : "bands") << "\n";
        if (args.methodIca)
            cout << "  hpFreq       : " << args.hpFreq << " Hz, trace high-pass " << args.traceHpFreq
                 << " Hz (" << (args.traceProjection ? "projection" : "robust") << ")\n";
        else
            cout << "  emgBand      : " << args.bandLow << " - " << args.bandHigh << " Hz\n"
                 << "  gain         : " << (args.gainMode == 2 ? "full" : args.gainMode == 1 ? "wiener" : "power")
                 << " over " << args.gainWindowMs << " ms\n";
        cout << "  thresholdFct : " << args.thresholdFactor << "\n"
             << "  refractory   : " << args.refractorySamples << " samples\n"
             << "  groups       : " << args.groupChannels.size() << "\n";
        for (size_t g = 0; g < args.groupChannels.size(); ++g) {
            cout << "    group " << (g+1) << " (id=" << args.groupIds[g]
                 << ", " << args.groupChannels[g].size() << " ch):";
            for (int c : args.groupChannels[g]) cout << ' ' << c;
            cout << "\n";
        }
    }

    FILE *fdat = std::fopen(datPath.c_str(), "rb");
    if (!fdat) {
        cerr << "process_extractemg: cannot open " << datPath
             << ": " << std::strerror(errno) << "\n";
        return EXIT_FAILURE;
    }

    // ------------------------------------------------------------------
    //  PASS 1 — identify EMG component for each group (parallel-safe)
    //
    //  Each iteration is independent: separate FILE* descriptor opened
    //  inside the parallel region (fopen/fseek/fread is not thread-safe
    //  on a shared FILE*), separate FastICA run, separate model.  The
    //  identifyComponent function itself is internally OpenMP-parallel
    //  in its pow3 inner kernel; the threads are split between the two
    //  levels (probes × pow3 step), so every thread works whatever the
    //  number of probes.
    // ------------------------------------------------------------------
    vector<GroupRuntime> runtime(args.groupChannels.size());
    for (size_t g = 0; g < args.groupChannels.size(); ++g)
        runtime[g].channels = args.groupChannels[g];

    // Stage progress on the terminal (drawn to /dev/tty, so it shows even
    // when the wrapper captures output): ICA -- identification of each
    // probe's EMG component; CLEAN -- the streaming pass over the .dat
    // (subtraction, EMG trace); WRITE -- events and waveforms per probe.
    // A failure ends the bar with a red cross instead of the tick.
    const size_t nGroups = runtime.size();
    BlockProgress prog(args.basename);
    struct FailOnExit {
        BlockProgress &p;
        bool ok = false;
        ~FailOnExit() { if (!ok) p.setFailed(); }
    } progGuard{prog};

    double pass1Seconds = 0.0, pass2Seconds = 0.0;
    if (args.methodIca) {
        if (!icaPasses(args, datPath, fdat, totalSamples, runtime, prog, pass1Seconds, pass2Seconds)) {
            std::fclose(fdat);
            return EXIT_FAILURE;
        }
    } else {
        // Three passes over the .dat: the envelope, the covariances, the removal.
        const auto start = std::chrono::steady_clock::now();
        prog.beginStage("CLEAN", 3 * totalSamples);
        if (!bandsProcess(args, fdat, totalSamples, runtime, prog)) {
            std::fclose(fdat);
            return EXIT_FAILURE;
        }
        prog.endStage();
        pass2Seconds = secondsSince(start);
    }
    std::fclose(fdat);

    // ------------------------------------------------------------------
    //  Detect events for each group (parallel across probes)
    // ------------------------------------------------------------------
    const auto pass3Start = std::chrono::steady_clock::now();
    vector<vector<int64_t>> allEvents(runtime.size());
    #pragma omp parallel for schedule(dynamic, 1) if(runtime.size() > 1)
    for (int gi = 0; gi < (int)runtime.size(); ++gi) {
        const size_t g = (size_t)gi;
        allEvents[g] = detectEvents(args, runtime[g].model, runtime[g].emgAu);
    }
    if (args.verbose) {
        for (size_t g = 0; g < runtime.size(); ++g)
            cout << "Group " << (g+1)
                 << " (id=" << args.groupIds[g] << "): "
                 << allEvents[g].size() << " EMG events detected\n";
    }

    // ------------------------------------------------------------------
    //  Write .res.emg.<id> (timestamps) + .spk.emg.<id> (waveforms)
    //
    //  Parallel across probes: separate output paths, no shared state
    //  except the read-only original .dat which extractWaveforms mmaps
    //  (mmap is thread-safe for concurrent reads).
    // ------------------------------------------------------------------
    bool writeFailed = false;
    int  writeFailGroup = -1;
    long long groupsWritten = 0;
    prog.beginStage("WRITE", (long long)nGroups);
    #pragma omp parallel for schedule(dynamic, 1) if(runtime.size() > 1)
    for (int gi = 0; gi < (int)runtime.size(); ++gi) {
        if (writeFailed) continue;
        const size_t g = (size_t)gi;
        const int    id = args.groupIds[g];

        // .res.emg.<id>
        std::ostringstream resOss;
        resOss << args.basename << ".res.emg." << id;
        FILE *fres = std::fopen(resOss.str().c_str(), "wb");
        if (!fres) {
            #pragma omp critical
            {
                cerr << "process_extractemg: cannot open " << resOss.str()
                     << " for write: " << std::strerror(errno) << "\n";
                if (!writeFailed) { writeFailed = true; writeFailGroup = (int)g; }
            }
            continue;
        }
        if (!allEvents[g].empty()
            && std::fwrite(allEvents[g].data(), sizeof(int64_t),
                           allEvents[g].size(), fres) != allEvents[g].size()) {
            #pragma omp critical
            {
                cerr << "process_extractemg: short write of .res.emg." << id << "\n";
                if (!writeFailed) { writeFailed = true; writeFailGroup = (int)g; }
            }
            std::fclose(fres);
            continue;
        }
        if (!neurosuite::core::closeChecked(fres)) {
            #pragma omp critical
            {
                cerr << "process_extractemg: writing .res.emg." << id << " failed\n";
                if (!writeFailed) { writeFailed = true; writeFailGroup = (int)g; }
            }
            continue;
        }

        // .spk.emg.<id>
        if (args.writeWaveforms) {
            std::ostringstream spkOss;
            spkOss << args.basename << ".spk.emg." << id;
            if (!extractWaveforms(args, datPath, id,
                                  runtime[g].channels,
                                  allEvents[g], spkOss.str())) {
                #pragma omp critical
                { if (!writeFailed) { writeFailed = true; writeFailGroup = (int)g; } }
            }
        }
        #pragma omp critical(emg_progress)
        prog.setPosition(++groupsWritten);
    }
    if (writeFailed) {
        cerr << "process_extractemg: output write failed at group "
             << writeFailGroup
             << " (id=" << args.groupIds[(size_t)writeFailGroup] << ")\n";
        return EXIT_FAILURE;
    }

    // ------------------------------------------------------------------
    //  Write metadata sidecar  <session>.emg.meta.yaml
    // ------------------------------------------------------------------
    {
        const string mp = args.basename + ".emg.meta.yaml";
        std::ofstream f(mp);
        if (!f) {
            cerr << "process_extractemg: cannot open " << mp << " for write\n";
            return EXIT_FAILURE;
        }
        f << "# Generated by " << programVersion << "\n"
          << "samplingRate: " << args.samplingRate << "\n"
          << "method: "       << (args.methodIca ? "ica" : "bands") << "\n";
        if (args.methodIca)
            f << "hpFreq: "       << args.hpFreq << "\n"
              << "traceHpFreq: "  << args.traceHpFreq << "\n"
              << "trace: "        << (args.traceProjection ? "projection" : "robust") << "\n";
        else
            f << "emgBand: [" << args.bandLow << ", " << args.bandHigh << "]\n"
              << "gain: " << (args.gainMode == 2 ? "full" : args.gainMode == 1 ? "wiener" : "power") << "\n"
              << "gainWindowMs: " << args.gainWindowMs << "\n"
              << "burstFactor: " << args.burstFactor << "\n"
              << "minRankOne: " << args.minRankOne << "\n";
        f << "minFlatness: "  << args.minFlatness << "\n"
          << "thresholdFactor: " << args.thresholdFactor << "\n"
          << "envelopeWindowMs: " << args.envelopeWindowMs << "\n"
          << "refractorySamples: " << args.refractorySamples << "\n"
          << "spikeLength: " << args.spikeLength << "\n"
          << "peakSampleIndex: " << args.peakSampleIndex << "\n"
          << "groups:\n";
        for (size_t g = 0; g < runtime.size(); ++g) {
            const auto &r = runtime[g];
            if (!args.methodIca) {
                writeBandsRecord(f, args, g, r, allEvents[g].size());
                continue;
            }
            f << "  - id: " << args.groupIds[g] << "\n"
              << "    nEvents: " << allEvents[g].size() << "\n"
              << "    uniformityScore: " << r.model.uniformityScore << "\n"
              << "    flatness: " << r.flatness << "\n"
              << "    removed: " << (r.removes && args.writeCleanDat ? "true" : "false") << "\n"
              << "    eigenvalueRatio: " << r.model.eigenvalueRatio << "\n"
              << "    threshold: " << r.model.threshold << "\n"
              << "    medianEnvelope: " << r.model.medianEmgEnvelope << "\n"
              << "    fastica:\n"
              << "      search: " << r.model.icaSearch << "\n"
              << "      iterations: " << r.model.nIcaSweeps << "\n"
              << "      converged: " << (r.model.converged ? "true" : "false") << "\n"
              << "    channels: [";
            for (size_t c = 0; c < r.channels.size(); ++c) {
                if (c) f << ", ";
                f << r.channels[c];
            }
            f << "]\n"
              << "    channelMean: [";
            for (size_t c = 0; c < r.chanMean.size(); ++c) {
                if (c) f << ", ";
                f << r.chanMean[c];
            }
            f << "]\n"
              << "    loading: [";       // As — mixing column for EMG IC
            for (size_t c = 0; c < r.model.loading.size(); ++c) {
                if (c) f << ", ";
                f << r.model.loading[c];
            }
            f << "]\n"
              << "    unmixing: [";      // Ws — applied to centred raw to get EMG_au
            for (size_t c = 0; c < r.model.unmixing.size(); ++c) {
                if (c) f << ", ";
                f << r.model.unmixing[c];
            }
            f << "]\n";
            if (!args.traceProjection) {
                f << "    estimateChannels: [";   // the channels the robust trace is taken over
                for (size_t u = 0; u < r.used.size(); ++u) {
                    if (u) f << ", ";
                    f << r.channels[r.used[u]];
                }
                f << "]\n"
                  << "    robustSd: [";           // SD of xh / As on each of them
                for (size_t u = 0; u < r.robustSd.size(); ++u) {
                    if (u) f << ", ";
                    f << r.robustSd[u];
                }
                f << "]\n";
            }
        }
        if (args.verbose)
            cout << "metadata written → " << mp << "\n";
    }

    prog.endStage();
    if (args.verbose)
        if (args.methodIca)
            cout << "time: identification " << pass1Seconds << " s, streaming "
                 << pass2Seconds << " s, events and waveforms "
                 << secondsSince(pass3Start) << " s\n";
        else
            cout << "time: the three passes " << pass2Seconds << " s, events and waveforms "
                 << secondsSince(pass3Start) << " s\n";
    progGuard.ok = true;
    prog.finish();
    return EXIT_SUCCESS;
}
