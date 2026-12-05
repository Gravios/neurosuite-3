// mergeshape_test.cpp -- compute/mergeshape.h: the waveforms behind a merge decision.
//
// Checked: two halves of one cell, one of them recorded 2 samples late, align onto one
// median (aligned_cos ~1, every shift 0 / -2 recovered, spread ~1); two cells give a low
// aligned_cos and spread well above 1; resid_var is the spikes' noise variance; the
// early / late thirds follow a drift in amplitude; the short-interval median holds the
// spikes that follow another within burstS; a median of fewer than minSub spikes is NaN.
// NEGATIVE CONTROLS: too few spikes -> not ok; no drift -> early == late within noise.
// No Qt, own main, run via ctest.

#include "compute/mergeshape.h"

#include <cstdio>
#include <random>

static int g_fail = 0, g_ran = 0;
static void check(bool ok, const char* what)
{
    ++g_ran;
    if (!ok) { std::printf("FAIL: %s\n", what); ++g_fail; }
}

static const int nS = 32, nC = 4;

static float shape(int cell, int s, int c)
{
    const double t = s - 14.0;
    if (cell == 0) return static_cast<float>(-100.0 * std::exp(-0.5 * t * t / 4.0) * (1.0 + c) / 4.0);
    return static_cast<float>(-100.0 * std::exp(-0.5 * (t - 1) * (t - 1) / 12.0) * (4.0 - c) / 4.0);
}

// n spikes of `cell`, delayed by `delay` samples, amplitude gain(i), noise sd; channel-major
static std::vector<float> make(int n, int cell, int delay, double sd, std::mt19937& rng,
                               double gain0 = 1.0, double gain1 = 1.0)
{
    std::normal_distribution<double> N(0.0, sd);
    std::vector<float> W(static_cast<size_t>(n) * nC * nS);
    for (int i = 0; i < n; ++i) {
        const double g = gain0 + (gain1 - gain0) * i / std::max(1, n - 1);
        for (int c = 0; c < nC; ++c)
            for (int s = 0; s < nS; ++s) {
                const int src = std::clamp(s - delay, 0, nS - 1);
                W[(static_cast<size_t>(i) * nC + c) * nS + s] = static_cast<float>(g * shape(cell, src, c) + N(rng));
            }
    }
    return W;
}

static std::vector<double> times(int n, double t0, double dt)
{
    std::vector<double> t(n);
    for (int i = 0; i < n; ++i) t[i] = t0 + i * dt;
    return t;
}

int main()
{
    std::mt19937 rng(7);
    const size_t P = static_cast<size_t>(nS) * nC;
    auto all = [](std::vector<double> a, const std::vector<double>& b) {
        a.insert(a.end(), b.begin(), b.end()); std::sort(a.begin(), a.end()); return a; };

    // one cell, B recorded 2 samples late
    auto A = make(300, 0, 0, 3.0, rng), B = make(300, 0, 2, 3.0, rng);
    auto tA = times(300, 0.0, 1.0), tB = times(300, 0.5, 1.0);
    auto R = mergeshape::compute(A, tA, B, tB, all(tA, tB), nS, nC);
    check(R.ok && R.mats.size() == mergeshape::names().size() * P, "ok, 17 matrices of nS x nC");
    check(R.alignedCos > 0.995, "one cell, one half 2 samples late: aligned_cos ~1");
    check(std::abs(R.shiftMeanB - R.shiftMeanA) > 1.5 && R.shiftSdA < 0.5 && R.shiftSdB < 0.5,
          "the 2-sample delay is recovered as a shift difference, the same for every spike");
    check(R.spreadA < 1.1 && R.spreadB < 1.1, "merging the two halves costs neither (spread ~1)");
    double v = 0; for (size_t p = 0; p < P; ++p) v += R.mats[4 * P + p]; v /= P;
    check(std::abs(v - 9.0) < 2.0, "resid_var_a is the noise variance (sd 3)");

    // two cells
    auto C = make(300, 1, 0, 3.0, rng);
    auto R2 = mergeshape::compute(A, tA, C, tB, all(tA, tB), nS, nC);
    check(R2.ok && R2.alignedCos < 0.8 && std::max(R2.spreadA, R2.spreadB) > 2.0,
          "two cells: low aligned_cos, the merge spreads them far past their own medians");

    // drift: B's amplitude falls from 1 to 0.5 over its spikes (time order = index order)
    auto D = make(300, 0, 0, 3.0, rng, 1.0, 0.5);
    auto R3 = mergeshape::compute(A, tA, D, tB, all(tA, tB), nS, nC);
    auto peak = [&](size_t k) { float m = 0; for (size_t p = 0; p < P; ++p) m = std::min(m, R3.mats[k * P + p]); return m; };
    check(peak(11) < 1.3 * peak(12), "a drift: B's early third is larger than its late third");
    check(std::abs(peak(9) - peak(10)) < 0.1 * std::abs(peak(9)), "NEGATIVE CONTROL: no drift in A, early == late");

    // bursts: every B spike 5 ms after an A spike -> all of B in short_isi; A spikes 1 s apart -> long
    auto tBb = tA; for (auto& x : tBb) x += 0.005;
    auto R4 = mergeshape::compute(A, tA, B, tBb, all(tA, tBb), nS, nC);
    check(std::isnan(R4.mats[16 * P]) && !std::isnan(R4.mats[15 * P]) && std::isnan(R4.mats[13 * P])
          && !std::isnan(R4.mats[14 * P]),
          "B's spikes 5 ms after A's: B all short-interval, A all long; the empty medians are NaN");

    auto R5 = mergeshape::compute(std::vector<float>(A.begin(), A.begin() + 4 * P), times(4, 0, 1), B, tB,
                                  all(times(4, 0, 1), tB), nS, nC);
    check(!R5.ok, "NEGATIVE CONTROL: fewer than minSub spikes in a cluster -> not ok");

    std::printf("%d/%d checks passed\n", g_ran - g_fail, g_ran);
    return g_fail ? 1 : 0;
}
