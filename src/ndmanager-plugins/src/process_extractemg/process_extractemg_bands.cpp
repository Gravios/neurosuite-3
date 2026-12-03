/***************************************************************************
    process_extractemg_bands.cpp
    ----------------------------
    The bands method of process_extractemg: the EMG as one distant,
    amplitude-modulated source, estimated band by band on the .dat.

    copyright  (C) 2026 neurosuite-3 contributors

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 3 of the License, or
    (at your option) any later version.
 ***************************************************************************/

/**
 * @file process_extractemg_bands.cpp
 *
 * The model (per group, one group per probe):
 *
 *     x[t,c] = a[c] · ( e[t] + r[t] ) + local[t,c]
 *
 * e is the EMG, a distant source: its loading a is the channels' gains, the
 * same at every frequency.  r is everything else with that loading (the
 * reference electrode's own signal, the far field); no spatial filter tells
 * it from e.  local is the LFP with spatial structure, the spikes and the
 * noise.  e comes in bursts and has one spectrum; r does not follow the
 * bursts.
 *
 * This follows the labbox EMG_removing toolbox (Chen 2019) step by step, with
 * second-order statistics in place of FastICA:
 *
 *   EMG periods   (EMG_Cluster.m)  windows of 0.5 s by the power of the
 *                 channel mean in the envelope band: quiet under the median,
 *                 burst over 4 × the median.
 *   loading a     (stage 1: ICA of the high-passed data in the EMG periods,
 *                 the flattest component)  the leading eigenvector of the
 *                 burst − quiet covariance in the envelope bands.  It is kept
 *                 only when that excess is one source (minRankOne) and a is
 *                 flat (minFlatness).
 *   unmixing w    (stage 2: ICA of the whitened wide band)  under the ICA
 *                 model the unmixing row of a source is C⁻¹a / (aᵀC⁻¹a): unit
 *                 gain on a, least power from everything else.  Here one per
 *                 band, from the quiet covariance of that band.
 *   removal       x − a · (w · x) at every frequency and time takes r out with
 *                 e (--gain full does that).  By default the estimate w_b · x_b
 *                 of each band is scaled by a gain from the EMG's power in
 *                 that band at that time, S = phi_b · (envelope − its quiet
 *                 level), against the band's quiet power N_b:
 *                     power   1 − sqrt( N_b / (S + N_b) )   band power unbiased
 *                     wiener  S / (S + N_b)                 least waveform error
 *                 so outside the bursts nothing is subtracted, and nothing is
 *                 under bandLow or over bandHigh.
 *
 * Bands: successive zero-phase 4th-order Butterworth low-passes, each taken
 * from what the one before left, so the bands sum to the signal exactly.
 *
 * Three passes over the .dat, each over segments with a margin on both sides
 * for the filters (8 / bandLow s: the slowest pole decays by e^-19 over it).
 * The segments are set by the sampling rate and bandLow, and every sum is
 * added in segment order, so the outputs do not depend on -k or on the
 * number of threads.
 *   1  channel means; the envelope band's power of the channel mean per window
 *   2  per band and window class, the channels' covariance (every stride-th
 *      sample, 8 × the band's upper edge per second)
 *   3  the estimates, the gains, the traces and the cleaned .dat
 */

#define _LARGEFILE_SOURCE
#define _FILE_OFFSET_BITS 64

#include "process_extractemg.h"
#include "progressbar.h"

#include <neurosuite/core/fileio64.hpp>
#include <neurosuite/core/fileops.hpp>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

#ifdef _OPENMP
#  include <omp.h>
#endif

using std::cerr;
using std::cout;
using std::string;
using std::vector;

namespace {

constexpr int     kLanes           = 8;      // channels filtered together (one SIMD loop)
constexpr double  kWindowSec       = 0.5;    // the windows the classes and the fits are made of
constexpr double  kBurstClass      = 4.0;    // burst windows: power over this × the median
constexpr int64_t kMinWindows      = 20;     // 10 s
constexpr int64_t kMinBurstWindows = 6;      // 3 s
constexpr int     kBins            = 8;      // envelope bins: quiet, then up to these quantiles
constexpr double  kBinQuantile[kBins - 1] = {0.5, 0.75, 0.85, 0.92, 0.96, 0.98, 0.99};
constexpr int     kFitFromBin      = 2;      // phi is fitted over the top quarter
constexpr int     kClasses         = kBins + 1;   // the bins, and the burst windows
constexpr int     kBurstIndex      = kBins;
constexpr double  kLoadingFraction = 0.01;   // diagonal loading of the covariance, × its mean diagonal
constexpr double  kMarginCycles    = 8.0;
constexpr int64_t kMinSegment      = int64_t{1} << 15;

// 4th-order Butterworth low-pass: two RBJ biquads with the Butterworth Qs.
struct LowPass4 {
    double b0[2], b1[2], b2[2], a1[2], a2[2];
};

LowPass4 designLowPass(double cutoffHz, double sampleRateHz)
{
    const double qs[2] = {1.0 / (2.0 * std::sin(std::numbers::pi / 8.0)),
                          1.0 / (2.0 * std::sin(3.0 * std::numbers::pi / 8.0))};
    const double w0 = 2.0 * std::numbers::pi * cutoffHz / sampleRateHz;
    const double c  = std::cos(w0);
    LowPass4 f{};
    for (int k = 0; k < 2; ++k) {
        const double alpha = std::sin(w0) / (2.0 * qs[k]);
        const double inv   = 1.0 / (1.0 + alpha);
        f.b0[k] = (1.0 - c) * 0.5 * inv;
        f.b1[k] = (1.0 - c) * inv;
        f.b2[k] = (1.0 - c) * 0.5 * inv;
        f.a1[k] = -2.0 * c * inv;
        f.a2[k] = (1.0 - alpha) * inv;
    }
    return f;
}

// One pass of the filter over kLanes signals (x[t * kLanes + lane]) from
// `from` in steps of `step`, n rows, after taking `base` off every lane.
inline void lowPassPass(const LowPass4 &f, const double *x, double *y, size_t n,
                        ptrdiff_t from, ptrdiff_t step, const double *base, const double *addBack)
{
    double z1[2][kLanes] = {}, z2[2][kLanes] = {};
    ptrdiff_t t = from;
    for (size_t i = 0; i < n; ++i, t += step) {
        double v[kLanes];
        const double *in = x + t * kLanes;
        for (int l = 0; l < kLanes; ++l) v[l] = in[l] - base[l];
        for (int k = 0; k < 2; ++k) {
#if !defined(_MSC_VER) || defined(__clang__)   // MSVC: simd needs /openmp:experimental (C7660)
            #pragma omp simd
#endif
            for (int l = 0; l < kLanes; ++l) {
                const double o = f.b0[k] * v[l] + z1[k][l];
                z1[k][l] = f.b1[k] * v[l] - f.a1[k] * o + z2[k][l];
                z2[k][l] = f.b2[k] * v[l] - f.a2[k] * o;
                v[l] = o;
            }
        }
        double *out = y + t * kLanes;
        for (int l = 0; l < kLanes; ++l) out[l] = v[l] + addBack[l];
    }
}

// Zero-phase low-pass of kLanes signals, x into y (n rows each): forward,
// then backward.  Each pass starts from the value it finds there (a
// low-pass passes a constant unchanged), so an offset makes no start-up step.
void zeroPhaseLowPass(const LowPass4 &f, const double *x, double *y, size_t n)
{
    if (n == 0) return;
    double first[kLanes], last[kLanes];
    for (int l = 0; l < kLanes; ++l) first[l] = x[l];
    lowPassPass(f, x, y, n, 0, 1, first, first);
    for (int l = 0; l < kLanes; ++l) last[l] = y[(n - 1) * kLanes + l];
    lowPassPass(f, y, y, n, static_cast<ptrdiff_t>(n) - 1, -1, last, last);
}

struct Plan {
    int64_t length    = 0;    // samples per segment
    int64_t margin    = 0;    // samples read on each side for the filters
    int64_t count     = 0;    // segments in the file
    int64_t window    = 0;    // samples per 0.5 s window
    int64_t nWindows  = 0;    // whole windows in the file
    int64_t envHalf   = 0;    // half the gain window, samples
    int     nEdges    = 0;
    int     nCov      = 0;    // bands 0 .. nCov-1 have a model (all but an untouched top band)
    vector<LowPass4> lowPass; // one per edge
    vector<int64_t>  stride;  // per band: every stride-th sample goes into its covariance
    LowPass4 envLow{}, envHigh{};
    bool     envHasHigh = false;
};

// ---------------------------------------------------------------------------
// The .dat in batches of whole segments.  begin(nTasks, f0, f1, rows) before
// a batch's work (f0..f1: the batch's own samples, rows: those of the .dat),
// work(task, group, w0, w1, s0, s1, rows) for every (segment, group) of it in
// parallel (rows: the samples w0..w1, the segment s0..s1 with its margins),
// end(f0, f1) after, in order.  The tasks of a batch are numbered segment by
// segment, group by group.
// ---------------------------------------------------------------------------
using BeginFn = std::function<void(size_t, int64_t, int64_t, const int16_t *)>;
using WorkFn  = std::function<void(size_t, size_t, int64_t, int64_t, int64_t, int64_t, const int16_t *)>;
using EndFn   = std::function<bool(int64_t, int64_t)>;

bool forEachSegment(const EmgArgs &args, std::FILE *fdat, int64_t totalSamples, size_t nGroups,
                    const Plan &plan, const BeginFn &begin, const WorkFn &work, const EndFn &end)
{
    int threads = 1;
#ifdef _OPENMP
    threads = std::max(1, omp_get_max_threads());
#endif
    const int64_t perBatch = std::max<int64_t>(
        {int64_t{1}, args.chunkSamples / plan.length,
         (static_cast<int64_t>(threads) + static_cast<int64_t>(nGroups) - 1) / static_cast<int64_t>(nGroups)});
    const size_t nCh = static_cast<size_t>(args.nChannels);
    vector<int16_t> buf;
    for (int64_t b0 = 0; b0 < plan.count; b0 += perBatch) {
        const int64_t b1 = std::min(plan.count, b0 + perBatch);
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
        const int nTasks = static_cast<int>((b1 - b0) * static_cast<int64_t>(nGroups));
        const int64_t f0 = b0 * plan.length;
        const int64_t f1 = std::min(totalSamples, b1 * plan.length);
        begin(static_cast<size_t>(nTasks), f0, f1, buf.data() + static_cast<size_t>(f0 - r0) * nCh);
        #pragma omp parallel for schedule(dynamic, 1)
        for (int task = 0; task < nTasks; ++task) {
            const size_t  g   = static_cast<size_t>(task) % nGroups;
            const int64_t seg = b0 + task / static_cast<int64_t>(nGroups);
            const int64_t s0  = seg * plan.length;
            const int64_t s1  = std::min(totalSamples, s0 + plan.length);
            const int64_t w0  = std::max<int64_t>(0, s0 - plan.margin);
            const int64_t w1  = std::min(totalSamples, s1 + plan.margin);
            work(static_cast<size_t>(task), g, w0, w1, s0, s1,
                 buf.data() + static_cast<size_t>(w0 - r0) * nCh);
        }
        if (!end(f0, f1)) return false;
    }
    return true;
}

// The bands of a group's channels over the rows w0..w1: sink(c0, lanes,
// band, data) for every block of up to kLanes channels (c0: the block's
// first index into the group) and every band, data[i * kLanes + lane] the
// band at row w0 + i.  Band nEdges is what the last low-pass left.
template <class Sink>
void splitBands(const int16_t *rows, size_t nCh, size_t wn, const GroupRuntime &r, const Plan &plan,
                bool wantTop, Sink &&sink)
{
    const size_t n = r.channels.size();
    vector<double> rest(wn * kLanes), low(wn * kLanes);
    for (size_t c0 = 0; c0 < n; c0 += kLanes) {
        const int lanes = static_cast<int>(std::min<size_t>(kLanes, n - c0));
        for (size_t i = 0; i < wn; ++i) {
            const int16_t *row = rows + i * nCh;
            double *out = rest.data() + i * kLanes;
            for (int l = 0; l < lanes; ++l)
                out[l] = static_cast<double>(row[static_cast<size_t>(r.channels[c0 + static_cast<size_t>(l)])])
                         - r.chanMean[c0 + static_cast<size_t>(l)];
            for (int l = lanes; l < kLanes; ++l) out[l] = 0.0;
        }
        for (int k = 0; k < plan.nEdges; ++k) {
            zeroPhaseLowPass(plan.lowPass[static_cast<size_t>(k)], rest.data(), low.data(), wn);
            sink(c0, lanes, k, low.data());
            if (k + 1 < plan.nEdges || wantTop) {
                const size_t total = wn * kLanes;
                for (size_t i = 0; i < total; ++i) rest[i] -= low[i];
            }
        }
        if (wantTop) sink(c0, lanes, plan.nEdges, rest.data());
    }
}

// Solves (C + loading) w = a by Cholesky, then scales w to unit gain on a.
// The uniform weights a / (a·a) when C is empty or not positive definite.
vector<double> minimumVarianceWeights(const vector<double> &cov, const vector<double> &a)
{
    const size_t n = a.size();
    double aa = 0.0, trace = 0.0;
    for (size_t i = 0; i < n; ++i) { aa += a[i] * a[i]; trace += cov[i * n + i]; }
    vector<double> uniform(n);
    for (size_t i = 0; i < n; ++i) uniform[i] = a[i] / aa;
    if (!(trace > 0.0)) return uniform;
    vector<double> L(cov);
    const double load = kLoadingFraction * trace / static_cast<double>(n);
    for (size_t i = 0; i < n; ++i) L[i * n + i] += load;
    for (size_t j = 0; j < n; ++j) {
        double d = L[j * n + j];
        for (size_t k = 0; k < j; ++k) d -= L[j * n + k] * L[j * n + k];
        if (!(d > 0.0)) return uniform;
        d = std::sqrt(d);
        L[j * n + j] = d;
        for (size_t i = j + 1; i < n; ++i) {
            double s = L[i * n + j];
            for (size_t k = 0; k < j; ++k) s -= L[i * n + k] * L[j * n + k];
            L[i * n + j] = s / d;
        }
    }
    vector<double> w(a);
    for (size_t i = 0; i < n; ++i) {                 // L y = a
        double s = w[i];
        for (size_t k = 0; k < i; ++k) s -= L[i * n + k] * w[k];
        w[i] = s / L[i * n + i];
    }
    for (size_t i = n; i-- > 0;) {                   // Lᵀ w = y
        double s = w[i];
        for (size_t k = i + 1; k < n; ++k) s -= L[k * n + i] * w[k];
        w[i] = s / L[i * n + i];
    }
    double gain = 0.0;
    for (size_t i = 0; i < n; ++i) gain += w[i] * a[i];
    if (!(gain > 0.0)) return uniform;
    for (double &v : w) v /= gain;
    return w;
}

double quadratic(const vector<double> &w, const vector<double> &cov)
{
    const size_t n = w.size();
    double s = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double row = 0.0;
        for (size_t j = 0; j < n; ++j) row += cov[i * n + j] * w[j];
        s += w[i] * row;
    }
    return s;
}

// The sums of pass 2 for one group: per class and band, the upper triangle
// of Σ x xᵀ and the number of samples in it.
struct CovSums {
    size_t n = 0;
    int    nCov = 0;
    vector<double>  sum;     // [class][band][i * n + j], j >= i
    vector<int64_t> count;   // [class][band]
    void init(size_t nch, int bands)
    {
        n = nch; nCov = bands;
        sum.assign(static_cast<size_t>(kClasses) * static_cast<size_t>(bands) * n * n, 0.0);
        count.assign(static_cast<size_t>(kClasses) * static_cast<size_t>(bands), 0);
    }
    double *at(int cls, int band)
    {
        return sum.data() + (static_cast<size_t>(cls) * static_cast<size_t>(nCov) + static_cast<size_t>(band)) * n * n;
    }
    int64_t &countAt(int cls, int band)
    {
        return count[static_cast<size_t>(cls) * static_cast<size_t>(nCov) + static_cast<size_t>(band)];
    }
    void add(const CovSums &o)
    {
        for (size_t i = 0; i < sum.size(); ++i) sum[i] += o.sum[i];
        for (size_t i = 0; i < count.size(); ++i) count[i] += o.count[i];
    }
    // The covariance of the classes [c0, c1) of a band, symmetric, per sample.
    vector<double> covariance(int band, int c0, int c1, int64_t *samples = nullptr)
    {
        vector<double> c(n * n, 0.0);
        int64_t k = 0;
        for (int cls = c0; cls < c1; ++cls) {
            const double *s = at(cls, band);
            for (size_t i = 0; i < n * n; ++i) c[i] += s[i];
            k += countAt(cls, band);
        }
        if (samples) *samples = k;
        if (k > 0)
            for (size_t i = 0; i < n; ++i)
                for (size_t j = i; j < n; ++j) {
                    const double v = c[i * n + j] / static_cast<double>(k);
                    c[i * n + j] = v;
                    c[j * n + i] = v;
                }
        return c;
    }
};

int16_t toInt16(double v)
{
    const long iv = std::lrint(v);
    return static_cast<int16_t>(std::clamp<long>(iv, -32768, 32767));
}

string groupFile(const EmgArgs &args, size_t g, const char *type)
{
    std::ostringstream oss;
    oss << args.basename << type << args.groupIds[g];
    return oss.str();
}

// The model of one group from the sums of pass 2.
void buildModel(const EmgArgs &args, const Plan &plan, CovSums &sums, GroupRuntime &r)
{
    BandsModel &m = r.bands;
    const size_t n = r.channels.size();
    const int nBands = plan.nCov;

    vector<int> env;
    for (int b = m.emgFirst; b <= m.emgLast; ++b)
        if (m.inEnvelope[static_cast<size_t>(b)]) env.push_back(b);

    // The loading: the leading eigenvector of the burst − quiet covariance
    // of the envelope bands.
    vector<double> a(n, 1.0);
    if (m.windows < kMinWindows) {
        m.notRemovedBecause = "the recording is shorter than 10 s";
    } else if (m.burstWindows < kMinBurstWindows) {
        m.notRemovedBecause = "no EMG bursts (under 3 s of windows over 4 x the median envelope power)";
    } else {
        vector<double> excess(n * n, 0.0);
        for (int b : env) {
            const vector<double> burst = sums.covariance(b, kBurstIndex, kBurstIndex + 1);
            const vector<double> quiet = sums.covariance(b, 0, 1);
            for (size_t i = 0; i < n * n; ++i) excess[i] += burst[i] - quiet[i];
        }
        vector<double> values, vectors;
        jacobiEigenSym(excess, static_cast<int>(n), values, vectors, 200);
        size_t lead = 0;
        double total = 0.0;
        for (size_t k = 0; k < values.size(); ++k) {
            total += std::fabs(values[k]);
            if (values[k] > values[lead]) lead = k;
        }
        m.rankOne = (total > 0.0 && values[lead] > 0.0) ? values[lead] / total : 0.0;
        double sum = 0.0, norm = 0.0;
        for (size_t i = 0; i < n; ++i) {
            sum  += vectors[i * n + lead];
            norm += vectors[i * n + lead] * vectors[i * n + lead];
        }
        const double flat = (norm > 0.0) ? std::fabs(sum) / std::sqrt(norm * static_cast<double>(n)) : 0.0;
        r.flatness = flat;
        std::ostringstream why;
        if (m.rankOne < args.minRankOne)
            why << "the bursts' excess is not one source (leading share " << m.rankOne
                << " < " << args.minRankOne << ")";
        else if (flat < args.minFlatness)
            why << "the bursts' source is not flat (cos(loading, 1) = " << flat
                << " < " << args.minFlatness << ")";
        m.notRemovedBecause = why.str();
        if (m.notRemovedBecause.empty())
            for (size_t i = 0; i < n; ++i)           // mean 1: the traces are in .dat counts
                a[i] = vectors[i * n + lead] * static_cast<double>(n) / sum;
    }
    if (!m.notRemovedBecause.empty() && r.flatness == 0.0) r.flatness = 1.0;   // the uniform loading in use
    m.loading = a;
    r.removes = m.notRemovedBecause.empty();

    // Per band: the weights (under the EMG band from every window: there is
    // no EMG there to keep out of them), the quiet power of the estimate, and
    // its power in every envelope bin.
    m.weights.assign(static_cast<size_t>(nBands), {});
    m.noise.assign(static_cast<size_t>(nBands), 0.0);
    m.phi.assign(static_cast<size_t>(nBands), 0.0);
    m.excess.assign(static_cast<size_t>(nBands), 0.0);
    vector<vector<double>> binPower(static_cast<size_t>(nBands), vector<double>(kBins, 0.0));
    vector<double> binWeight(kBins, 0.0);
    for (int b = 0; b < nBands; ++b) {
        const size_t bi = static_cast<size_t>(b);
        const vector<double> quiet = sums.covariance(b, 0, 1);
        m.weights[bi] = minimumVarianceWeights(b < m.emgFirst ? sums.covariance(b, 0, kBins) : quiet, a);
        m.noise[bi]   = quadratic(m.weights[bi], quiet);
        for (int j = 0; j < kBins; ++j) {
            int64_t samples = 0;
            const vector<double> c = sums.covariance(b, j, j + 1, &samples);
            binPower[bi][static_cast<size_t>(j)] = quadratic(m.weights[bi], c);
            if (b == m.emgLast)
                binWeight[static_cast<size_t>(j)] = static_cast<double>(samples);
        }
        m.excess[bi] = quadratic(m.weights[bi], sums.covariance(b, kBurstIndex, kBurstIndex + 1)) - m.noise[bi];
    }
    vector<double> envelope(kBins, 0.0);
    for (int b : env)
        for (int j = 0; j < kBins; ++j)
            envelope[static_cast<size_t>(j)] += binPower[static_cast<size_t>(b)][static_cast<size_t>(j)];
    m.envelopeQuiet = envelope[0];

    // phi_b: the slope of the band's power on the envelope's, over the bins
    // of the top quarter, weighted by their sizes.
    if (r.removes) {
        double sw = 0.0, sx = 0.0;
        for (int j = kFitFromBin; j < kBins; ++j) {
            sw += binWeight[static_cast<size_t>(j)];
            sx += binWeight[static_cast<size_t>(j)] * (envelope[static_cast<size_t>(j)] - m.envelopeQuiet);
        }
        const double mx = sw > 0.0 ? sx / sw : 0.0;
        for (int b = m.emgFirst; b <= m.emgLast; ++b) {
            const size_t bi = static_cast<size_t>(b);
            double sy = 0.0;
            for (int j = kFitFromBin; j < kBins; ++j)
                sy += binWeight[static_cast<size_t>(j)] * binPower[bi][static_cast<size_t>(j)];
            const double my = sw > 0.0 ? sy / sw : 0.0;
            double sxy = 0.0, sxx = 0.0;
            for (int j = kFitFromBin; j < kBins; ++j) {
                const double dx = envelope[static_cast<size_t>(j)] - m.envelopeQuiet - mx;
                sxy += binWeight[static_cast<size_t>(j)] * dx * (binPower[bi][static_cast<size_t>(j)] - my);
                sxx += binWeight[static_cast<size_t>(j)] * dx * dx;
            }
            m.phi[bi] = (sxx > 0.0 && sxy > 0.0) ? sxy / sxx : 0.0;
        }
    }
}

}  // namespace

bool bandsProcess(const EmgArgs &args, std::FILE *fdat, int64_t totalSamples,
                  vector<GroupRuntime> &runtime, BlockProgress &prog)
{
    const size_t nGroups = runtime.size();
    const size_t nCh     = static_cast<size_t>(args.nChannels);
    const double fs      = args.samplingRate;

    // ---- the bands and the plan --------------------------------------------
    vector<double> edges;
    const double top = 0.45 * fs;
    if (args.bandLow < top) edges.push_back(args.bandLow);
    for (double e : args.bandEdges)
        if (e > args.bandLow && e < args.bandHigh && e < top) edges.push_back(e);
    const bool hasHigh = args.bandHigh < top && args.bandHigh > args.bandLow;
    if (hasHigh) edges.push_back(args.bandHigh);
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    if (edges.empty()) {
        cerr << "process_extractemg: --emg-band " << args.bandLow << "," << args.bandHigh
             << " leaves no band under 0.45 x the sampling rate\n";
        return false;
    }

    Plan plan;
    plan.nEdges   = static_cast<int>(edges.size());
    plan.nCov     = hasHigh ? plan.nEdges : plan.nEdges + 1;
    plan.margin   = static_cast<int64_t>(std::ceil(kMarginCycles * fs / edges.front()));
    plan.length   = std::max<int64_t>(kMinSegment, 8 * plan.margin);
    plan.count    = (totalSamples + plan.length - 1) / plan.length;
    plan.window   = std::max<int64_t>(1, std::llround(kWindowSec * fs));
    plan.nWindows = totalSamples / plan.window;
    plan.envHalf  = std::max<int64_t>(1, std::llround(0.5e-3 * args.gainWindowMs * fs));
    for (double e : edges) plan.lowPass.push_back(designLowPass(e, fs));
    for (int b = 0; b < plan.nCov; ++b) {
        const double upper = b < plan.nEdges ? edges[static_cast<size_t>(b)] : 0.5 * fs;
        plan.stride.push_back(std::max<int64_t>(1, static_cast<int64_t>(fs / (8.0 * upper))));
    }
    const int emgFirst = 1;
    const int emgLast  = plan.nCov - 1;
    vector<char> inEnvelope(static_cast<size_t>(plan.nCov), 0);
    bool anyEnvelope = false;
    for (int b = emgFirst; b <= emgLast; ++b)
        if (edges[static_cast<size_t>(b) - 1] >= args.envelopeFrom) {
            inEnvelope[static_cast<size_t>(b)] = 1;
            anyEnvelope = true;
        }
    if (!anyEnvelope) inEnvelope[static_cast<size_t>(emgLast)] = 1;
    double envelopeLow = edges[static_cast<size_t>(emgLast) - 1];
    for (int b = emgLast; b >= emgFirst; --b)
        if (inEnvelope[static_cast<size_t>(b)]) envelopeLow = edges[static_cast<size_t>(b) - 1];
    plan.envLow     = designLowPass(envelopeLow, fs);
    plan.envHasHigh = hasHigh;
    if (hasHigh) plan.envHigh = designLowPass(args.bandHigh, fs);

    for (auto &r : runtime) {
        r.bands.edges      = edges;
        r.bands.emgFirst   = emgFirst;
        r.bands.emgLast    = emgLast;
        r.bands.inEnvelope = inEnvelope;
        r.bands.windows    = plan.nWindows;
        r.chanMean.assign(r.channels.size(), 0.0);
    }
    if (args.verbose) {
        cout << "  bands (Hz): under " << edges.front() << " kept";
        for (int b = emgFirst; b <= emgLast; ++b) {
            cout << "; " << edges[static_cast<size_t>(b) - 1] << "-";
            if (b < plan.nEdges) cout << edges[static_cast<size_t>(b)]; else cout << 0.5 * fs;
            if (inEnvelope[static_cast<size_t>(b)]) cout << " (envelope)";
        }
        if (hasHigh) cout << "; over " << args.bandHigh << " kept";
        cout << "\n  segments: " << plan.count << " of " << plan.length << " samples, margin "
             << plan.margin << "; windows of " << plan.window << " samples\n";
    }

    // ---- pass 1: channel means, and the envelope power of the channel mean per window ----
    vector<vector<int64_t>> channelSum(nGroups);
    vector<vector<double>>  windowPower(nGroups);
    for (size_t g = 0; g < nGroups; ++g) {
        channelSum[g].assign(runtime[g].channels.size(), 0);
        windowPower[g].assign(static_cast<size_t>(plan.nWindows) + 1, 0.0);
    }
    struct MeanTask {
        vector<int64_t> sum;
        vector<double>  power;      // per window from firstWindow
        int64_t         firstWindow = 0;
    };
    vector<MeanTask> meanTasks;
    auto meanWork = [&](size_t task, size_t g, int64_t w0, int64_t w1, int64_t s0, int64_t s1,
                        const int16_t *rows) {
        const GroupRuntime &r = runtime[g];
        const size_t n  = r.channels.size();
        const size_t wn = static_cast<size_t>(w1 - w0);
        MeanTask &out = meanTasks[task];
        out.sum.assign(n, 0);
        vector<double> mean(wn * kLanes, 0.0), low(wn * kLanes);
        for (size_t i = 0; i < wn; ++i) {
            const int16_t *row = rows + i * nCh;
            int64_t s = 0;
            const bool inside = static_cast<int64_t>(i) + w0 >= s0 && static_cast<int64_t>(i) + w0 < s1;
            for (size_t c = 0; c < n; ++c) {
                const int16_t v = row[static_cast<size_t>(r.channels[c])];
                s += v;
                if (inside) out.sum[c] += v;
            }
            mean[i * kLanes] = static_cast<double>(s) / static_cast<double>(n);
        }
        zeroPhaseLowPass(plan.envLow, mean.data(), low.data(), wn);
        for (size_t i = 0; i < wn; ++i) mean[i * kLanes] -= low[i * kLanes];
        if (plan.envHasHigh) {
            zeroPhaseLowPass(plan.envHigh, mean.data(), low.data(), wn);
            mean.swap(low);
        }
        out.firstWindow = s0 / plan.window;
        out.power.assign(static_cast<size_t>((s1 - 1) / plan.window - out.firstWindow + 1), 0.0);
        for (int64_t t = s0; t < s1; ++t) {
            const double v = mean[static_cast<size_t>(t - w0) * kLanes];
            out.power[static_cast<size_t>(t / plan.window - out.firstWindow)] += v * v;
        }
    };
    auto meanEnd = [&](int64_t, int64_t f1) {
        for (size_t task = 0; task < meanTasks.size(); ++task) {
            const size_t g = task % nGroups;
            for (size_t c = 0; c < meanTasks[task].sum.size(); ++c) channelSum[g][c] += meanTasks[task].sum[c];
            for (size_t k = 0; k < meanTasks[task].power.size(); ++k) {
                const size_t w = static_cast<size_t>(meanTasks[task].firstWindow) + k;
                if (w < windowPower[g].size()) windowPower[g][w] += meanTasks[task].power[k];
            }
        }
        prog.setPosition(f1);
        return true;
    };
    if (!forEachSegment(args, fdat, totalSamples, nGroups, plan,
                        [&](size_t nTasks, int64_t, int64_t, const int16_t *) { meanTasks.assign(nTasks, {}); },
                        meanWork, meanEnd))
        return false;

    // ---- the window classes ---------------------------------------------------
    vector<vector<int8_t>> windowBin(nGroups);
    vector<vector<char>>   windowBurst(nGroups);
    for (size_t g = 0; g < nGroups; ++g) {
        GroupRuntime &r = runtime[g];
        for (size_t c = 0; c < r.channels.size(); ++c)
            r.chanMean[c] = static_cast<double>(channelSum[g][c]) / static_cast<double>(totalSamples);
        const size_t nw = static_cast<size_t>(plan.nWindows);
        windowBin[g].assign(nw, 0);
        windowBurst[g].assign(nw, 0);
        if (nw == 0) continue;
        vector<double> sorted(windowPower[g].begin(), windowPower[g].begin() + static_cast<ptrdiff_t>(nw));
        std::sort(sorted.begin(), sorted.end());
        double edge[kBins - 1];
        for (int k = 0; k < kBins - 1; ++k)
            edge[k] = sorted[std::min(nw - 1, static_cast<size_t>(kBinQuantile[k] * static_cast<double>(nw)))];
        const double median = edge[0];
        for (size_t w = 0; w < nw; ++w) {
            const double p = windowPower[g][w];
            int bin = 0;
            while (bin < kBins - 1 && p >= edge[bin]) ++bin;
            windowBin[g][w] = static_cast<int8_t>(bin);
            if (p > kBurstClass * median) { windowBurst[g][w] = 1; ++r.bands.burstWindows; }
            if (bin == 0) ++r.bands.quietWindows;
        }
    }

    // ---- pass 2: the channels' covariance per band and window class -------------
    vector<CovSums> sums(nGroups);
    for (size_t g = 0; g < nGroups; ++g) sums[g].init(runtime[g].channels.size(), plan.nCov);
    vector<CovSums> covTasks;
    auto covWork = [&](size_t task, size_t g, int64_t w0, int64_t w1, int64_t s0, int64_t s1,
                       const int16_t *rows) {
        const GroupRuntime &r = runtime[g];
        const size_t n  = r.channels.size();
        const size_t wn = static_cast<size_t>(w1 - w0);
        CovSums &out = covTasks[task];
        out.init(n, plan.nCov);
        // The kept rows of every band: t in s0..s1 with t % stride == 0.
        vector<vector<float>> kept(static_cast<size_t>(plan.nCov));
        vector<int64_t> first(static_cast<size_t>(plan.nCov)), rowsKept(static_cast<size_t>(plan.nCov));
        for (int b = 0; b < plan.nCov; ++b) {
            const size_t  bi = static_cast<size_t>(b);
            const int64_t st = plan.stride[bi];
            first[bi]    = (s0 + st - 1) / st * st;
            rowsKept[bi] = first[bi] < s1 ? (s1 - 1 - first[bi]) / st + 1 : 0;
            kept[bi].assign(static_cast<size_t>(rowsKept[bi]) * n, 0.0f);
        }
        splitBands(rows, nCh, wn, r, plan, plan.nCov > plan.nEdges,
                   [&](size_t c0, int lanes, int band, const double *data) {
            if (band >= plan.nCov) return;
            const size_t  bi = static_cast<size_t>(band);
            const int64_t st = plan.stride[bi];
            for (int64_t k = 0; k < rowsKept[bi]; ++k) {
                const double *in = data + static_cast<size_t>(first[bi] + k * st - w0) * kLanes;
                float *o = kept[bi].data() + static_cast<size_t>(k) * n + c0;
                for (int l = 0; l < lanes; ++l) o[l] = static_cast<float>(in[l]);
            }
        });
        vector<double> x(n);
        for (int b = 0; b < plan.nCov; ++b) {
            const size_t  bi = static_cast<size_t>(b);
            const int64_t st = plan.stride[bi];
            for (int64_t k = 0; k < rowsKept[bi]; ++k) {
                const int64_t w = (first[bi] + k * st) / plan.window;
                if (w >= plan.nWindows) break;
                const float *row = kept[bi].data() + static_cast<size_t>(k) * n;
                for (size_t i = 0; i < n; ++i) x[i] = static_cast<double>(row[i]);
                const int bin = windowBin[g][static_cast<size_t>(w)];
                const bool burst = windowBurst[g][static_cast<size_t>(w)] != 0;
                for (int pass = 0; pass < (burst ? 2 : 1); ++pass) {
                    const int cls = pass == 0 ? bin : kBurstIndex;
                    double *acc = out.at(cls, b);
                    for (size_t i = 0; i < n; ++i) {
                        const double xi = x[i];
                        double *ai = acc + i * n;
#if !defined(_MSC_VER) || defined(__clang__)   // (as above)
                        #pragma omp simd
#endif
                        for (size_t j = i; j < n; ++j) ai[j] += xi * x[j];
                    }
                    ++out.countAt(cls, b);
                }
            }
        }
    };
    auto covEnd = [&](int64_t, int64_t f1) {
        for (size_t task = 0; task < covTasks.size(); ++task) sums[task % nGroups].add(covTasks[task]);
        prog.setPosition(totalSamples + f1);
        return true;
    };
    if (!forEachSegment(args, fdat, totalSamples, nGroups, plan,
                        [&](size_t nTasks, int64_t, int64_t, const int16_t *) { covTasks.assign(nTasks, {}); },
                        covWork, covEnd))
        return false;

    for (size_t g = 0; g < nGroups; ++g) {
        buildModel(args, plan, sums[g], runtime[g]);
        const BandsModel &m = runtime[g].bands;
        if (!runtime[g].removes && args.writeCleanDat)
            cerr << "process_extractemg: group id " << args.groupIds[g] << ": " << m.notRemovedBecause
                 << "; its channels are copied unchanged\n";
        if (args.verbose) {
            cout << "  group " << (g + 1) << " (id=" << args.groupIds[g] << "): windows " << m.windows
                 << ", quiet " << m.quietWindows << ", burst " << m.burstWindows << "; excess one-source share "
                 << m.rankOne << ", flatness " << runtime[g].flatness << "\n";
            for (int b = emgFirst; b <= emgLast; ++b) {
                const size_t bi = static_cast<size_t>(b);
                cout << "    " << edges[bi - 1] << "-" << (b < plan.nEdges ? edges[bi] : 0.5 * fs)
                     << " Hz: quiet power " << m.noise[bi] << ", EMG in the bursts " << m.excess[bi]
                     << " (x" << (m.noise[bi] > 0.0 ? m.excess[bi] / m.noise[bi] : 0.0) << "), phi "
                     << m.phi[bi] << "\n";
            }
        }
    }
    sums.clear();
    sums.shrink_to_fit();

    // ---- pass 3: the estimates, the gains, the traces, the cleaned .dat -----------
    struct Trace { std::FILE *file = nullptr; string path; };
    vector<Trace> emgFiles(nGroups), flatFiles(nGroups), envFiles(nGroups);
    std::FILE *fclean = nullptr;
    const string cleanPath = args.basename + "-emgclean.dat";
    bool ok = true;
    auto openOut = [&](Trace &t, const string &path) {
        t.path = path;
        t.file = std::fopen(path.c_str(), "wb");
        if (!t.file) {
            cerr << "process_extractemg: cannot open " << path << " for write: " << std::strerror(errno) << "\n";
            ok = false;
        }
    };
    if (args.writeEmgTrace)
        for (size_t g = 0; g < nGroups && ok; ++g) {
            openOut(emgFiles[g],  groupFile(args, g, ".emg."));
            if (ok) openOut(flatFiles[g], groupFile(args, g, ".flat.emg."));
            if (ok) openOut(envFiles[g],  groupFile(args, g, ".env.emg."));
        }
    if (ok && args.writeCleanDat) {
        fclean = std::fopen(cleanPath.c_str(), "wb");
        if (!fclean) {
            cerr << "process_extractemg: cannot open " << cleanPath << " for write: " << std::strerror(errno) << "\n";
            ok = false;
        }
    }
    for (auto &r : runtime) r.emgAu.assign(static_cast<size_t>(totalSamples), 0.0f);

    struct ApplyTask {
        vector<float> emg, flat, env, envelopeBand;
        vector<int64_t> runs;       // start, end pairs of the burst runs in the segment
        int64_t s0 = 0;
    };
    vector<ApplyTask> applyTasks;
    vector<int16_t> cleanBuf;
    int64_t cleanFirst = 0;
    vector<vector<int64_t>> runs(nGroups);
    auto applyWork = [&](size_t task, size_t g, int64_t w0, int64_t w1, int64_t s0, int64_t s1,
                         const int16_t *rows) {
        const GroupRuntime &r = runtime[g];
        const BandsModel   &m = r.bands;
        const size_t n  = r.channels.size();
        const size_t wn = static_cast<size_t>(w1 - w0);
        const int64_t e0 = std::max(w0, s0 - plan.envHalf);
        const int64_t e1 = std::min(w1, s1 + plan.envHalf);
        const size_t  en = static_cast<size_t>(e1 - e0);
        const size_t  ns = static_cast<size_t>(s1 - s0);
        vector<vector<double>> y(static_cast<size_t>(plan.nCov), vector<double>(en, 0.0));
        splitBands(rows, nCh, wn, r, plan, plan.nCov > plan.nEdges,
                   [&](size_t c0, int lanes, int band, const double *data) {
            if (band >= plan.nCov) return;
            const double *w = m.weights[static_cast<size_t>(band)].data() + c0;
            double *out = y[static_cast<size_t>(band)].data();
            const double *in = data + static_cast<size_t>(e0 - w0) * kLanes;
            for (size_t i = 0; i < en; ++i) {
                double s = 0.0;
                for (int l = 0; l < lanes; ++l) s += w[l] * in[i * kLanes + static_cast<size_t>(l)];
                out[i] += s;
            }
        });
        // The envelope: the power of the envelope bands' estimate over the gain window.
        vector<double> envBand(en, 0.0), prefix(en + 1, 0.0);
        for (int b = m.emgFirst; b <= m.emgLast; ++b)
            if (m.inEnvelope[static_cast<size_t>(b)])
                for (size_t i = 0; i < en; ++i) envBand[i] += y[static_cast<size_t>(b)][i];
        for (size_t i = 0; i < en; ++i) prefix[i + 1] = prefix[i] + envBand[i] * envBand[i];

        ApplyTask &out = applyTasks[task];
        out.s0 = s0;
        out.emg.resize(ns); out.flat.resize(ns); out.env.resize(ns); out.envelopeBand.resize(ns);
        const double burstLevel = args.burstFactor * m.envelopeQuiet;
        int64_t runStart = -1;
        for (int64_t t = s0; t < s1; ++t) {
            const size_t  i  = static_cast<size_t>(t - e0);
            const int64_t lo = std::max(e0, t - plan.envHalf), hi = std::min(e1, t + plan.envHalf + 1);
            const double p = (prefix[static_cast<size_t>(hi - e0)] - prefix[static_cast<size_t>(lo - e0)])
                             / static_cast<double>(hi - lo);
            const double over = std::max(p - m.envelopeQuiet, 0.0);
            double emg = 0.0, flat = 0.0;
            for (int b = 0; b < plan.nCov; ++b) {
                const size_t bi = static_cast<size_t>(b);
                const double v = y[bi][i];
                flat += v;
                if (b < m.emgFirst || b > m.emgLast) continue;
                double gain = 0.0;
                if (args.gainMode == 2) {
                    gain = 1.0;
                } else {
                    const double s = m.phi[bi] * over, total = s + m.noise[bi];
                    if (total > 0.0 && s > 0.0)
                        gain = args.gainMode == 1 ? s / total : 1.0 - std::sqrt(m.noise[bi] / total);
                }
                emg += gain * v;
            }
            if (args.gainMode == 2) emg = flat;      // the whole flat component, the band under bandLow too
            const size_t k = static_cast<size_t>(t - s0);
            out.emg[k]  = static_cast<float>(emg);
            out.flat[k] = static_cast<float>(flat);
            out.env[k]  = static_cast<float>(std::sqrt(p));
            out.envelopeBand[k] = static_cast<float>(envBand[i]);
            const bool burst = r.removes && burstLevel > 0.0 && p >= burstLevel;
            if (burst && runStart < 0) runStart = t;
            if (!burst && runStart >= 0) { out.runs.push_back(runStart); out.runs.push_back(t); runStart = -1; }
        }
        if (runStart >= 0) { out.runs.push_back(runStart); out.runs.push_back(s1); }
        if (fclean && r.removes) {
            int16_t *clean = cleanBuf.data() + static_cast<size_t>(s0 - cleanFirst) * nCh;
            const int16_t *raw = rows + static_cast<size_t>(s0 - w0) * nCh;
            for (size_t k = 0; k < ns; ++k) {
                const double e = static_cast<double>(out.emg[k]);
                for (size_t c = 0; c < n; ++c) {
                    const size_t ch = static_cast<size_t>(r.channels[c]);
                    clean[k * nCh + ch] = toInt16(static_cast<double>(raw[k * nCh + ch]) - m.loading[c] * e);
                }
            }
        }
    };
    // The cleaned buffer starts as a copy of the batch's rows: the channels outside
    // every group, and the groups not cleaned, pass through.
    auto applyBegin = [&](size_t nTasks, int64_t f0, int64_t f1, const int16_t *rows) {
        applyTasks.assign(nTasks, {});
        if (!fclean) return;
        cleanFirst = f0;
        cleanBuf.assign(rows, rows + static_cast<size_t>(f1 - f0) * nCh);
    };
    vector<int16_t> traceBuf;
    auto writeTrace = [&](Trace &t, const vector<float> &v) {
        traceBuf.resize(v.size());
        for (size_t i = 0; i < v.size(); ++i) traceBuf[i] = toInt16(static_cast<double>(v[i]));
        if (std::fwrite(traceBuf.data(), sizeof(int16_t), traceBuf.size(), t.file) != traceBuf.size()) {
            cerr << "process_extractemg: short write to " << t.path << "\n";
            return false;
        }
        return true;
    };
    auto applyEnd = [&](int64_t f0, int64_t f1) {
        for (size_t task = 0; task < applyTasks.size(); ++task) {
            const size_t g = task % nGroups;
            const ApplyTask &t = applyTasks[task];
            std::copy(t.envelopeBand.begin(), t.envelopeBand.end(),
                      runtime[g].emgAu.begin() + static_cast<ptrdiff_t>(t.s0));
            runs[g].insert(runs[g].end(), t.runs.begin(), t.runs.end());
            if (args.writeEmgTrace
                && !(writeTrace(emgFiles[g], t.emg) && writeTrace(flatFiles[g], t.flat)
                     && writeTrace(envFiles[g], t.env)))
                return false;
        }
        if (fclean) {
            const size_t count = static_cast<size_t>(f1 - f0) * nCh;
            if (std::fwrite(cleanBuf.data(), sizeof(int16_t), count, fclean) != count) {
                cerr << "process_extractemg: short write to clean dat\n";
                return false;
            }
        }
        prog.setPosition(2 * totalSamples + f1);
        return true;
    };
    if (ok) ok = forEachSegment(args, fdat, totalSamples, nGroups, plan, applyBegin, applyWork, applyEnd);

    for (size_t g = 0; g < nGroups; ++g)
        for (Trace *t : {&emgFiles[g], &flatFiles[g], &envFiles[g]})
            if (t->file && !neurosuite::core::closeChecked(t->file)) {
                cerr << "process_extractemg: writing " << t->path << " failed\n";
                ok = false;
            }
    if (fclean && !neurosuite::core::closeChecked(fclean)) {
        cerr << "process_extractemg: writing the clean dat failed\n";
        ok = false;
    }
    if (!ok) return false;

    // ---- the burst intervals, and the events' threshold ---------------------------
    const int64_t joinGap = 8 * plan.envHalf;     // runs closer than four gain windows are one burst
    for (size_t g = 0; g < nGroups; ++g) {
        GroupRuntime &r = runtime[g];
        vector<int64_t> merged;
        for (size_t k = 0; k + 1 < runs[g].size(); k += 2) {
            if (!merged.empty() && runs[g][k] - merged.back() < joinGap) merged.back() = runs[g][k + 1];
            else { merged.push_back(runs[g][k]); merged.push_back(runs[g][k + 1]); }
        }
        r.bands.burstIntervals = static_cast<int64_t>(merged.size() / 2);
        for (size_t k = 0; k + 1 < merged.size(); k += 2) r.bands.burstSamples += merged[k + 1] - merged[k];
        const string path = groupFile(args, g, ".bst.emg.");
        std::FILE *f = std::fopen(path.c_str(), "wb");
        const bool wrote = f && (merged.empty()
                                 || std::fwrite(merged.data(), sizeof(int64_t), merged.size(), f) == merged.size());
        if (!f || !neurosuite::core::closeChecked(f) || !wrote) {
            cerr << "process_extractemg: writing " << path << " failed\n";
            return false;
        }

        // The events are detected, as before, on the envelope bands' estimate:
        // threshold = factor × 1.4826 × median |trace| (every step-th sample).
        const size_t step = std::max<size_t>(1, r.emgAu.size() / 1000000);
        vector<double> sample;
        for (size_t t = 0; t < r.emgAu.size(); t += step) sample.push_back(std::fabs(static_cast<double>(r.emgAu[t])));
        double median = 0.0;
        if (!sample.empty()) {
            std::nth_element(sample.begin(), sample.begin() + static_cast<ptrdiff_t>(sample.size() / 2), sample.end());
            median = sample[sample.size() / 2];
        }
        r.model.medianEmgEnvelope = median;
        r.model.threshold         = args.thresholdFactor * 1.4826 * median;
        r.model.loading           = r.bands.loading;
    }
    return true;
}
