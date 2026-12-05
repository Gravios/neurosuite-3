#ifndef KLUSTERS_COMPUTE_MERGESHAPE_H
#define KLUSTERS_COMPUTE_MERGESHAPE_H
/*
 * mergeshape.h -- the waveforms behind a merge decision, after alignment.
 *
 * For two clusters A and B (a pair the curator merged, or looked at and left):
 *   1. the pooled median M of A and B (per point, the upper middle of an even count,
 *      as nth_element at size / 2);
 *   2. every spike of both moved by the integer shift s in [-maxShift, maxShift] that
 *      maximises sum_t x(t + s) M(t) over the samples maxShift .. nS - maxShift - 1,
 *      the edges held (x'(t) = x(clamp(t + s)));
 *   3. from the aligned spikes, nS x nC matrices (sample-major, [s * nC + c]):
 *        median_a, median_b, median_ab                      per-point medians
 *        resid_mean_a, resid_var_a  (likewise _b, _ab)        mean and variance (population)
 *                                                             of x - own median
 *        median_a_early, median_a_late (likewise _b)          the first and last third of
 *                                                             the cluster's spikes in time
 *        median_a_short_isi, median_a_long_isi (likewise _b)  spikes whose preceding spike
 *                                                             of A u B is closer than
 *                                                             burstS, and the rest
 *      a median of fewer than minSub spikes is NaN;
 *   4. scalars: aligned_cos (median_a vs median_b, no lag: they share an alignment),
 *      spread_a = sum(resid_var_a + (resid_mean_a + median_a - median_ab)^2)
 *                 / sum(resid_var_a + resid_mean_a^2)
 *      -- the mean square residual of A's spikes about the merged median over that about
 *      their own (1: the merge costs A nothing) -- likewise spread_b, and the mean and
 *      standard deviation of each cluster's shifts.
 *
 * Inputs: waveforms channel-major per spike ([c * nS + s], as tmReadSpikeFloat gives
 * them), each cluster's spike times (s) in the same order, and every spike time of A u B
 * sorted (the preceding-interval test uses all of them, not only the ones read).
 * Header-only, no Qt: compiled into Klusters and into test/mergeshape_test.cpp.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

namespace mergeshape {

inline const std::vector<std::string>& names()
{
    static const std::vector<std::string> n = {
        "median_a", "median_b", "median_ab",
        "resid_mean_a", "resid_var_a", "resid_mean_b", "resid_var_b", "resid_mean_ab", "resid_var_ab",
        "median_a_early", "median_a_late", "median_b_early", "median_b_late",
        "median_a_short_isi", "median_a_long_isi", "median_b_short_isi", "median_b_long_isi"};
    return n;
}

struct Result {
    bool ok = false;
    int nS = 0, nC = 0;
    std::vector<float> mats;              // names().size() matrices of nS * nC, in names() order
    double alignedCos = std::numeric_limits<double>::quiet_NaN();
    double spreadA = std::numeric_limits<double>::quiet_NaN();
    double spreadB = std::numeric_limits<double>::quiet_NaN();
    double shiftMeanA = 0, shiftSdA = 0, shiftMeanB = 0, shiftSdB = 0;
    long usedA = 0, usedB = 0;
};

namespace detail {

// per-point upper-middle median over the rows `rows` of X (each nS * nC, sample-major)
inline void medianOf(const std::vector<std::vector<float>>& X, const std::vector<size_t>& rows,
                     size_t nPts, int minSub, float* out)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    if (static_cast<int>(rows.size()) < minSub || rows.empty()) {
        std::fill(out, out + nPts, nan);
        return;
    }
    std::vector<float> col(rows.size());
    for (size_t p = 0; p < nPts; ++p) {
        for (size_t i = 0; i < rows.size(); ++i) col[i] = X[rows[i]][p];
        std::nth_element(col.begin(), col.begin() + col.size() / 2, col.end());
        out[p] = col[col.size() / 2];
    }
}

inline void residStats(const std::vector<std::vector<float>>& X, const std::vector<size_t>& rows,
                       const float* med, size_t nPts, float* mean, float* var)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    if (rows.empty() || std::isnan(med[0])) {
        std::fill(mean, mean + nPts, nan);
        std::fill(var, var + nPts, nan);
        return;
    }
    for (size_t p = 0; p < nPts; ++p) {
        double s = 0, s2 = 0;
        for (size_t r : rows) {
            const double d = static_cast<double>(X[r][p]) - med[p];
            s += d; s2 += d * d;
        }
        const double m = s / rows.size();
        mean[p] = static_cast<float>(m);
        var[p] = static_cast<float>(std::max(0.0, s2 / rows.size() - m * m));
    }
}

}  // namespace detail

/// A, B: waveforms, channel-major per spike, nA * nC * nS and nB * nC * nS floats;
/// tA, tB: their times (s); allSorted: every spike time of A u B, sorted.
inline Result compute(const std::vector<float>& A, const std::vector<double>& tA,
                      const std::vector<float>& B, const std::vector<double>& tB,
                      const std::vector<double>& allSorted, int nS, int nC,
                      int maxShift = 4, double burstS = 0.020, int minSub = 5)
{
    Result R;
    R.nS = nS; R.nC = nC;
    const size_t nPts = static_cast<size_t>(nS) * static_cast<size_t>(nC);
    const size_t nA = tA.size(), nB = tB.size();
    if (nS < 2 * maxShift + 2 || nC < 1 || nA < static_cast<size_t>(minSub) || nB < static_cast<size_t>(minSub)
        || A.size() < nA * nPts || B.size() < nB * nPts)
        return R;
    // sample-major copies: X[i][s * nC + c]
    std::vector<std::vector<float>> X(nA + nB, std::vector<float>(nPts));
    for (size_t i = 0; i < nA + nB; ++i) {
        const float* w = (i < nA) ? &A[i * nPts] : &B[(i - nA) * nPts];
        for (int c = 0; c < nC; ++c)
            for (int s = 0; s < nS; ++s) X[i][static_cast<size_t>(s) * nC + c] = w[static_cast<size_t>(c) * nS + s];
    }
    std::vector<size_t> all(nA + nB), ra(nA), rb(nB);
    for (size_t i = 0; i < nA + nB; ++i) all[i] = i;
    for (size_t i = 0; i < nA; ++i) ra[i] = i;
    for (size_t i = 0; i < nB; ++i) rb[i] = nA + i;
    // 1. pooled median; 2. shifts
    std::vector<float> M(nPts);
    detail::medianOf(X, all, nPts, 1, M.data());
    std::vector<int> shift(nA + nB, 0);
    std::vector<float> tmp(nPts);
    for (size_t i = 0; i < nA + nB; ++i) {
        double best = -std::numeric_limits<double>::infinity();
        int bs = 0;
        for (int sh = -maxShift; sh <= maxShift; ++sh) {
            double dot = 0;
            for (int s = maxShift; s < nS - maxShift; ++s)
                for (int c = 0; c < nC; ++c)
                    dot += static_cast<double>(X[i][static_cast<size_t>(s + sh) * nC + c]) * M[static_cast<size_t>(s) * nC + c];
            if (dot > best) { best = dot; bs = sh; }       // first best: ties keep the smaller shift
        }
        shift[i] = bs;
        if (bs != 0) {
            for (int s = 0; s < nS; ++s) {
                const int src = std::clamp(s + bs, 0, nS - 1);
                for (int c = 0; c < nC; ++c) tmp[static_cast<size_t>(s) * nC + c] = X[i][static_cast<size_t>(src) * nC + c];
            }
            X[i] = tmp;
        }
    }
    auto msd = [&](const std::vector<size_t>& rows, double& m, double& sd) {
        double s = 0, s2 = 0;
        for (size_t r : rows) { s += shift[r]; s2 += static_cast<double>(shift[r]) * shift[r]; }
        m = s / rows.size(); sd = std::sqrt(std::max(0.0, s2 / rows.size() - m * m));
    };
    msd(ra, R.shiftMeanA, R.shiftSdA);
    msd(rb, R.shiftMeanB, R.shiftSdB);
    // 3. matrices
    const size_t K = names().size();
    R.mats.assign(K * nPts, std::numeric_limits<float>::quiet_NaN());
    auto mat = [&](size_t k) { return &R.mats[k * nPts]; };
    detail::medianOf(X, ra, nPts, minSub, mat(0));
    detail::medianOf(X, rb, nPts, minSub, mat(1));
    detail::medianOf(X, all, nPts, minSub, mat(2));
    detail::residStats(X, ra, mat(0), nPts, mat(3), mat(4));
    detail::residStats(X, rb, mat(1), nPts, mat(5), mat(6));
    detail::residStats(X, all, mat(2), nPts, mat(7), mat(8));
    // the first / last third in time, and short / long preceding interval
    auto split = [&](const std::vector<size_t>& rows, const std::vector<double>& t, size_t off,
                     size_t kEarly, size_t kShort) {
        std::vector<size_t> byT(rows);
        std::sort(byT.begin(), byT.end(), [&](size_t x, size_t y) { return t[x - off] < t[y - off]; });
        const size_t third = byT.size() / 3;
        std::vector<size_t> early(byT.begin(), byT.begin() + third), late(byT.end() - third, byT.end());
        detail::medianOf(X, early, nPts, minSub, mat(kEarly));
        detail::medianOf(X, late, nPts, minSub, mat(kEarly + 1));
        std::vector<size_t> sh, lo;
        for (size_t r : rows) {
            const double x = t[r - off];
            auto it = std::lower_bound(allSorted.begin(), allSorted.end(), x);   // the spike itself
            const bool hasPrev = it != allSorted.begin();
            const double gap = hasPrev ? x - *std::prev(it) : std::numeric_limits<double>::infinity();
            (gap < burstS ? sh : lo).push_back(r);
        }
        detail::medianOf(X, sh, nPts, minSub, mat(kShort));
        detail::medianOf(X, lo, nPts, minSub, mat(kShort + 1));
    };
    split(ra, tA, 0, 9, 13);
    split(rb, tB, nA, 11, 15);
    // 4. scalars
    const float *ma = mat(0), *mb = mat(1), *mab = mat(2);
    double dab = 0, daa = 0, dbb = 0;
    for (size_t p = 0; p < nPts; ++p) { dab += ma[p] * mb[p]; daa += ma[p] * ma[p]; dbb += mb[p] * mb[p]; }
    if (daa > 0 && dbb > 0) R.alignedCos = dab / std::sqrt(daa * dbb);
    auto spread = [&](const float* m, const float* mu, const float* var) {
        double merged = 0, own = 0;
        for (size_t p = 0; p < nPts; ++p) {
            const double d = static_cast<double>(mu[p]) + m[p] - mab[p];
            merged += var[p] + d * d;
            own += var[p] + static_cast<double>(mu[p]) * mu[p];
        }
        return own > 0 ? merged / own : std::numeric_limits<double>::quiet_NaN();
    };
    R.spreadA = spread(ma, mat(3), mat(4));
    R.spreadB = spread(mb, mat(5), mat(6));
    R.usedA = static_cast<long>(nA);
    R.usedB = static_cast<long>(nB);
    R.ok = true;
    return R;
}

}  // namespace mergeshape

#endif
