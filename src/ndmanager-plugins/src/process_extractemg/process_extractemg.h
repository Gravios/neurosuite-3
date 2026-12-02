/***************************************************************************
    process_extractemg.h
    --------------------
    Shared types and declarations for process_extractemg.

    EMG component identification and removal for multichannel
    extracellular .dat recordings.

    Two methods (EmgArgs::methodIca).  The default, bands, is described in
    process_extractemg_bands.cpp.  The rest of this comment is the ica
    method: a C++ port of the algorithmic core of
    the labbox MATLAB EMG_removing toolbox (Chen 2019), using FastICA
    deflation pow3 (faithful port of FastICA_25/fpica.m, case 10):

      1. spatial-mode identification via FastICA on a high-pass-filtered
         subsample, picking the IC whose channel loading is most
         spatially uniform (max |sum(A[:,k]/||A[:,k]||)|),
      2. the component's trace: per sample, the mean over the channels
         of the high-passed signal divided by the loading As, leaving
         out the channels far from the channels' median (spikes),
      3. subtraction of the trace from every channel in the group,
         scaled by As, when As is flat (cos(As, 1) >= minFlatness),
      4. discrete event detection from the |EMG_au| envelope.

    The "groups" passed in via --channel-groups are typically probes
    (one entry per probe, channels = union of that probe's
    anatomicalDescription groups).  All groups share a single output
    .dat (each group writes only to its own channels — no overlap).

    OpenMP parallelism
    ------------------
      - Pass 1 FastICA: across-probes parallel via 'omp parallel for' over
        groups, with the dat ID-window pre-loaded into a shared buffer.
      - Pass 1 inner pow3 kernel: parallel reduction over t.
      - Pass 2 trace: parallel over (probe, segment) pairs; subtraction:
        over blocks of samples (each probe writes to disjoint channels of
        bufClean).

    copyright  (C) 2026 neurosuite-3 contributors

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 3 of the License, or
    (at your option) any later version.
 ***************************************************************************/

#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <functional>
#include <vector>

// ---------------------------------------------------------------------------
// CLI parameters
// ---------------------------------------------------------------------------
struct EmgArgs {
    std::string basename;            // session basename (no extension)
    int         nChannels    = 0;    // total channels in dat
    double      samplingRate = 0.0;  // Hz

    // Per-group channel lists.  groupChannels[g] is a vector of 0-based
    // channel indices into the dat for group g.  Wrapper-side semantics:
    // each group is conventionally one probe, with channels gathered
    // from the union of that probe's anatomicalDescription groups.
    // Channels not in any group pass through unchanged.
    std::vector<std::vector<int>> groupChannels;

    // Output filename suffixes for per-group artefacts (.emg.<id>,
    // .res.emg.<id>, .spk.emg.<id>, and the metadata-yaml entry id).
    // When empty, defaults to 1..groupChannels.size().
    std::vector<int> groupIds;

    int         spikeLength      = 32;     // samples per event waveform
    int         peakSampleIndex  = 16;     // index of peak within waveform

    double      hpFreq           = 100.0;  // high-pass cutoff (Hz)
    // High-pass (Hz) of the EMG trace, zero-phase, before it is subtracted and
    // its envelope taken: the component is found on high-passed data, so the
    // full-band trace also carries whatever lower-frequency signal (the LFP)
    // its unmixing row picks up.  < 0 → hpFreq; 0 → full band.
    double      traceHpFreq      = -1.0;
    double      thresholdFactor  = 5.0;    // threshold = factor * MAD(|EMG_au|)
    double      envelopeWindowMs = 20.0;   // smoothing window for envelope
    int         refractorySamples = 0;     // 0 → fill in from envelopeWindowMs
    int         peakSearchLength = 0;      // 0 → refractorySamples
    int         downsample       = 3;      // for component identification

    double      noiseStartSec    = 0.0;    // window for component identification
    double      noiseDurationSec = 60.0;
    int64_t     chunkSamples     = 1<<20;  // streaming chunk size, samples per channel

    bool        writeCleanDat    = true;   // <session>-emgclean.dat
    bool        writeEmgTrace    = true;   // <session>.emg.N
    bool        writeWaveforms   = true;   // <session>.spk.emg.N
    bool        verbose          = false;
    // FastICA search: false = one component, started from the direction of a
    // source equal on every channel, kept when it is uniform enough (else the
    // full search); true = the full deflation search always.
    bool        icaSearchAll     = false;
    // The EMG trace: false (robust, the default) = per sample, the mean over
    // the channels of high-passed x[t,c] / As[c], leaving out the channels
    // far from the channels' median (a spike); true = the projection
    // (x - mu) · Ws, which carries the spikes into every channel.
    bool        traceProjection  = false;
    // Only a component flat over the channels is subtracted: the group's
    // channels are left as they are when cos(As, 1) is under this.
    double      minFlatness      = 0.9;

    // ---- method ---------------------------------------------------------
    // false (bands, the default): the EMG as an amplitude-modulated source of
    // one flat loading, estimated band by band (process_extractemg_bands.cpp);
    // true: the FastICA port above.
    bool        methodIca        = false;
    // bands: nothing is removed under bandLow or above bandHigh (Hz); the
    // edges between split the EMG band.  Edges at or over 0.45 × the sampling
    // rate are dropped (the top band then runs to the Nyquist frequency).
    double      bandLow          = 30.0;
    double      bandHigh         = 2000.0;
    std::vector<double> bandEdges = {60.0, 100.0, 200.0, 600.0};
    // bands: the EMG envelope is the power of the estimate from this
    // frequency up (Hz), smoothed over gainWindowMs.
    double      envelopeFrom     = 200.0;
    double      gainWindowMs     = 50.0;
    // bands: 0 power (the band power of the cleaned signal is unbiased in the
    // bursts), 1 wiener (least waveform error), 2 full (gain 1 at every
    // frequency and time: the whole flat component, a re-referencing).
    int         gainMode         = 0;
    // bands: a burst is where the envelope power is over burstFactor × its
    // quiet level; the group is cleaned only when the bursts' excess
    // covariance is one source (leading eigenvalue share >= minRankOne).
    double      burstFactor      = 5.0;
    double      minRankOne       = 0.8;

    // GPU backend for the FastICA pow3 inner kernel.  "auto" picks the
    // first available among CUDA, HIP, SYCL, falling back to CPU.
    // String-form is parsed in main(); kept as enum here so the rest of
    // the code is type-safe.  IcaBackend lives in process_extractemg_gpu.h.
    int /*IcaBackend*/ backend = 0;   // = IcaBackend::Auto
};

// ---------------------------------------------------------------------------
// Per-group result of the identification pass.
//
// loading            mixing column for the EMG component
//                    (As in MATLAB notation; nch-vector, signal space).
//                    EMG signal in channel c is reconstructed as
//                        loading[c] * EMG_au[t]
// unmixing           unmixing row for the EMG component
//                    (Ws in MATLAB notation; nch-vector, signal space).
//                    EMG_au[t] is computed as dot( unmixing, x[t,:] - mu ).
// uniformityScore    |sum( loading / ||loading|| )| in [0, sqrt(nch)] —
//                    the diagnostic the MATLAB toolbox uses to select
//                    the EMG component out of all ICs.
// eigenvalueRatio    leading eigenvalue / sum(eigenvalues) of the spatial
//                    covariance, kept for diagnostics.
// threshold          absolute amplitude threshold for event detection,
//                    thresholdFactor * 1.4826 * median(|EMG_au|) over the
//                    identification window: of the high-passed trace, or
//                    with traceHpFreq 0 of the full-band one on the subsample.
// medianEmgEnvelope  that median(|EMG_au|) (for diagnostics).
// nIcaSweeps         number of fixed-point iterations consumed for the
//                    chosen component.
// converged          whether FastICA converged within maxIter for the
//                    chosen component.
// ---------------------------------------------------------------------------
// channelMean        per-channel mean over the identification window
//                    (used for both the FastICA centring and the Pass 2
//                    projection EMG_au[t] = (raw[t,:] - mu) · Ws).
struct GroupModel {
    std::vector<double> loading;            // As (nch)
    std::vector<double> unmixing;           // Ws (nch)
    std::vector<double> channelMean;        // μ  (nch) — over ID window
    double              uniformityScore   = 0.0;
    double              eigenvalueRatio   = 0.0;
    double              threshold         = 0.0;
    double              medianEmgEnvelope = 0.0;
    int                 nIcaSweeps        = 0;
    bool                converged         = false;
    std::string         icaSearch;          // "uniform", "all", or "all (uniform start rejected)"
};

// ---------------------------------------------------------------------------
// The bands method's model of one group (process_extractemg_bands.cpp).
//
// edges      the low-pass edges, ascending (Hz): band 0 is under edges[0],
//            band k is edges[k-1]..edges[k], the last band is over the last
//            edge.  emgFirst..emgLast are the bands the EMG is removed in.
// loading    a: the EMG's loading, mean 1 (so the traces are in .dat counts)
// weights    w_b per band (nBands × nch): unit gain on a, least power from
//            the quiet covariance (band 0: from all windows)
// noise      N_b: power of w_b · x_b in quiet windows
// phi        EMG power in band b per unit of envelope power over its quiet level
// excess     EMG power in band b in the burst windows
// ---------------------------------------------------------------------------
struct BandsModel {
    std::vector<double> edges;
    int                 emgFirst = 1, emgLast = 0;
    std::vector<char>   inEnvelope;         // per band
    std::vector<double> loading;
    std::vector<std::vector<double>> weights;
    std::vector<double> noise, phi, excess;
    double              envelopeQuiet  = 0.0;   // N_env: quiet power of the envelope bands' estimate
    double              rankOne        = 0.0;   // leading eigenvalue share of burst - quiet covariance
    int64_t             windows = 0, quietWindows = 0, burstWindows = 0;
    int64_t             burstIntervals = 0, burstSamples = 0;
    std::string         notRemovedBecause;      // empty: removed
};

// ---------------------------------------------------------------------------
// One group while the program runs.
// ---------------------------------------------------------------------------
struct GroupRuntime {
    std::vector<int>     channels;         // copy of groupChannels[g]
    std::vector<double>  chanMean;         // per-channel mean
    GroupModel           model;            // loading, threshold, etc.
    std::vector<float>   emgAu;            // full-session trace the events are detected on
    double               flatness = 0.0;   // cos(loading, 1)
    bool                 removes  = true;  // the trace is subtracted in the cleaned .dat
    std::vector<size_t>  used;             // ica, robust trace: indices into channels it is taken over
    std::vector<double>  robustSd;         // ica, robust trace: SD of the ratio, per used channel
    BandsModel           bands;            // bands method
};

class BlockProgress;

// The bands method: three passes over the .dat (envelope, covariances,
// removal).  Writes the cleaned .dat and the traces; leaves in every group
// its model, the trace the events are detected on (emgAu) and the
// threshold.  False on a read or write error (reported on stderr).
bool bandsProcess(const EmgArgs &args, std::FILE *fdat, int64_t totalSamples,
                  std::vector<GroupRuntime> &runtime, BlockProgress &prog);

// ---------------------------------------------------------------------------
// 4th-order Butterworth high-pass filter, two cascaded biquads in
// transposed-direct-form-II.  Stateful: each instance carries its own pair
// of (z1, z2) state variables and is meant to be applied to a single
// channel of a streaming signal.
//
// Coefficients are computed for the given digital cutoff once, then
// step() is called sample-by-sample.  Designed to be lightweight enough
// to instantiate one per (group × channel) pair.
// ---------------------------------------------------------------------------
class Butter4HP {
public:
    Butter4HP() = default;
    void   design(double cutoffHz, double sampleRateHz);
    double step(double x);
    void   reset();

private:
    // Two biquad stages: section[k] = {b0,b1,b2,a1,a2}
    double b0_[2] = {0,0}, b1_[2] = {0,0}, b2_[2] = {0,0};
    double a1_[2] = {0,0}, a2_[2] = {0,0};
    double z1_[2] = {0,0}, z2_[2] = {0,0};
};

// ---------------------------------------------------------------------------
// Symmetric eigendecomposition by Jacobi rotations.
//
// On entry  A is an n × n symmetric matrix (row-major, A[i*n + j]).
// On exit   eigenvalues holds the n eigenvalues (unsorted),
//           eigenvectors holds the corresponding eigenvectors as columns
//           (also row-major: eigenvectors[i*n + j] = i-th component of
//           j-th eigenvector).
//
// Returns true on convergence within maxSweeps × n^2 / 2 rotations.
//
// For our use case n is at most a few dozen, so the O(n^3) cost per
// sweep is irrelevant.  Numerically stable; no LAPACK dependency.
// ---------------------------------------------------------------------------
bool jacobiEigenSym(std::vector<double> &A,
                    int n,
                    std::vector<double> &eigenvalues,
                    std::vector<double> &eigenvectors,
                    int maxSweeps = 50);

// ---------------------------------------------------------------------------
// FastICA — Hyvärinen's fixed-point algorithm, direct C++ port of the
// labbox FastICA_25 toolbox (fastica.m / fpica.m / pcamat.m / whitenv.m)
// restricted to the configuration the MATLAB EMG_removing toolbox
// actually uses by default:
//
//     approach        = 'defl'         (deflation, one IC at a time)
//     g (nonlinearity)= 'pow3'         u → u³
//     finetune        = 'off'
//     stabilization   = 'off'
//     mu              = 1
//     epsilon         = 1e-4
//     maxIterations   = 1000
//     sampleSize      = 1
//     initState       = 'rand'
//
// Layout (N rows × nch cols, row-major)
// -------------------------------------
// Input  X       : N × nch matrix, X[t*nch + c] = sample t, channel c.
//                  Caller must have already removed per-channel mean
//                  (remmean).  Sample-major storage gives both the
//                  spatial-covariance kernel and the FastICA pow3 kernel
//                  contiguous t-strided reads, which is what we want for
//                  the typical regime N ≫ nch.
// Outputs
//   A           : nch × K mixing matrix, column-major  A[c + nch*k]
//                 (column k is the k-th IC's loading on channels)
//   W           : K × nch unmixing matrix, row-major   W[k*nch + c]
//                 (row k applied to a centred sample → IC k's value)
//
// Internally
//   - PCA on the channel covariance (jacobiEigenSym), no dimension
//     reduction
//   - whitening matrix  wm  = D^(-1/2) E^T
//     dewhitening       dwm = E D^(1/2)
//   - whiten the input → Z (also N × nch row-major)
//   - deflation loop with random init, projection orthogonal to already
//     accepted ICs, fixed-point pow3 update, normalisation, convergence
//     test on cosine to previous iterate (handles sign flip)
//
// Returns true if all K components converged within maxIter; otherwise
// returns false but still populates A, W with whatever components were
// successfully extracted (the caller can decide how strict to be).
//
// Determinism
// -----------
// The fixed-point algorithm starts from a random unit vector for each
// IC (except the first, when firstStart is given).  We expose a `seed`
// parameter so callers can request reproducible runs.  Pass 0 for
// nondeterministic seeding from std::random_device.
// ---------------------------------------------------------------------------
// Pow3 kernel injection
// ---------------------
// The pow3 inner update is the only heavy step per FastICA iteration
// and is also the only part that benefits from a GPU.  Callers pass a
// Pow3Kernel object (CPU / CUDA / HIP / SYCL) which has prepare(Z)
// called once and step(w, newW) called per iteration.  See
// process_extractemg_gpu.h for the interface.  Pass nullptr to use the
// CPU OpenMP fallback inline (no factory, no virtual call) — useful for
// the unit tests.
// ---------------------------------------------------------------------------
class Pow3Kernel;   // forward declaration (process_extractemg_gpu.h)

bool fastIcaDeflationPow3(const std::vector<double> &X,    // N × nch (row-major, sample-major)
                          int                       nch,
                          int                       N,
                          int                       K,
                          std::vector<double>      &A,     // nch × K (column-major: A[c + nch*k])
                          std::vector<double>      &W,     // K × nch (row-major:    W[k*nch + c])
                          int                      &outIterTotal,
                          int                      &outAcceptedK,
                          double                    epsilon         = 1e-4,
                          int                       maxIterations   = 1000,
                          int                       failureLimit    = 5,
                          uint64_t                  seed            = 0,
                          Pow3Kernel               *pow3Kernel      = nullptr,
                          // called with the fraction of the K components
                          // accepted so far (progress display); may be empty
                          const std::function<void(double)> &onProgress = {},
                          // when given (nch values): the first component's
                          // first start is the direction that extracts a
                          // source with this loading (whitening · start),
                          // not a random vector
                          const std::vector<double> *firstStart = nullptr);
