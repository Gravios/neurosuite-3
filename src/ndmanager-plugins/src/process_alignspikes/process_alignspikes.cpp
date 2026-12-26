/***************************************************************************
 * process_alignspikes.cpp
 *
 * Align spike waveform snippets to their true peak before PCA feature
 * extraction, eliminating shift-induced bimodality in feature space.
 *
 * ALGORITHM
 * ─────────
 * For each spike snippet in .spk.N (or .spkD.N):
 *
 *   1. Compute cross-channel energy E(t) = Σ_c |W[t, c]| over the spike
 *      snippet.  Two paths are supported, switched on alignSigma:
 *
 *      (A) alignSigma > 0  — circular cross-correlation against a stationary
 *          Gaussian template centred at peakSampleIndex.  E is computed over
 *          the FULL nSamples window directly from the .spk.N / .spkD.N
 *          snippet (no .fil read for discovery).  argmax_d xcorr(E, g)[d]
 *          IS the signed shift δ; sub-sample refinement uses parabolic
 *          interpolation on the xcorr around its discrete peak.
 *
 *      (B) alignSigma ≤ 0  — bounded argmax over [target − maxShift,
 *          target + maxShift].  For .spkD samples the temporal first-
 *          difference produces an energy zero-crossing at the original
 *          peak with lobes on either side, so this path re-reads each
 *          spike's window from .fil and applies the spatial operator
 *          only (no temporal diff), giving a peak-aligned signal.
 *
 *   2. Find foundSample = argmax E(t).
 *      Sub-sample refinement via parabolic interpolation reduces residual
 *      error from ±0.5 to ~±0.1 samples.
 *
 *   3. shift = foundSample − peakSampleIndex
 *
 *   4. If shift ≠ 0: re-read the spike window from the raw .fil at
 *      extTs = originalTs + shift, extract the group's channels, and
 *      (stderiv family) apply the extractor's transform on the fly via the
 *      shared core (neurosuite/core/spike_extract.hpp), following the seed
 *      convention the existing .spk was written with (detectStderivSeeding).
 *      Array-rolling is intentionally avoided — re-extraction is the
 *      only artifact-free method.
 *
 *   5. Write the updated .spk.N sorted by extTs.  .res.N is also updated
 *      so .res[i] = extTs[i] = originalTs[i] + shift[i] — i.e. .res points
 *      to the file sample where the peak now lands in the corresponding
 *      .spk[i].  Downstream tools (Klusters' nudge, process_refeaturize,
 *      any code that re-reads .fil at the .res offset) require this
 *      invariant; without it, re-extracted windows are mispositioned by
 *      shift[i] samples.  The pre-alignment .res.N is archived as
 *      .res.N.prealign so the original detection timestamps can be
 *      recovered if needed.
 *
 * USAGE
 * ─────
 *   process_alignspikes [options] basename electrodeGroup
 *
 *   -n  nTotalChannels    Total channels in .fil
 *   -c  channelList       Comma-separated channel IDs for this group
 *   -w  nSamples          Samples per spike waveform
 *   -p  peakSampleIndex   Target peak position (1-based, converted to 0-based)
 *   -m  maxShift          Max shift in samples [default: 3]
 *   --stderiv             Input/output is .spkD.N with SDIFF_ALLPAIRS re-extraction
 *   --min-score  f        Minimum relative energy score [0,1] to accept a shift;
 *                         spikes below threshold are left unshifted [default: 0.0]
 *   --top-channels N      Use only the N highest-amplitude channels per spike
 *                         for alignment energy [default: 0 = all]
 *   --align-sigma σ       Std (samples) of a stationary Gaussian template
 *                         circular-xcorr'd against the per-spike energy
 *                         over the FULL nSamples window.  When > 0, this
 *                         replaces the bounded-argmax discovery and
 *                         operates on the existing .spk.N / .spkD.N
 *                         snippet (no .fil read for discovery).  Set ≤ 0
 *                         to disable and use the legacy bounded-argmax
 *                         path.  [default: 0.0]
 *   -v                    Verbose
 *   -h                    Help
 *
 * OUTPUT FILES
 * ────────────
 *   basename.spk.G          overwritten in-place (aligned snippets, reordered by extTs)
 *   basename.res.G          overwritten in-place (.res[i] = extTs[i] after alignment)
 *   basename.res.G.prealign archived copy of pre-alignment .res
 *   basename.fet.G          caller must delete and re-run process_pca
 *   basename.pca.G          caller must delete and re-run process_pca
 *
 * copyright   (C) 2026 Gravios / NeuroSuite-3 contributors
 * GNU GPL v3 or later.
 ***************************************************************************/

#define _LARGEFILE_SOURCE
#define _FILE_OFFSET_BITS 64

#include <cstdio>
#include <neurosuite/core/databank.hpp>
#include <neurosuite/core/fileio64.hpp>
#include <neurosuite/core/signalfile.hpp>
#include <neurosuite/core/fileops.hpp>
#include <cstdlib>
#include <cstring>
#include <neurosuite/core/strsep.hpp>
#include <cmath>
#include <cstdint>
#include <vector>
#include <string>
#include <algorithm>
#include <numeric>
#include <climits>
#include <filesystem>
#include <system_error>
#include <stdexcept>
#include <neurosuite/core/custody.hpp>      // shared chain-of-custody resolver
#include <neurosuite/core/spike_extract.hpp> // shared window cut + stderiv transform
#include "sdiff_pairs.h"      // shared SDIFF_CUSTOM / _CAR pattern parser

// ── Custom spatial pattern (-P), empty unless supplied ────────────────────
// Realignment re-extracts from .fil, so it must reproduce EXACTLY the spatial
// transform the .spk was built with.  With a custom sdiffPairs pattern that is
// not all-pairs, and aligning with the wrong operator leaves the waveforms
// misaligned in the very space they are clustered in.
static std::vector<int>              g_customPartner;   // order 4: one partner per channel
static std::vector<std::vector<int>> g_customSets;      // order 5: reference set per channel
static neurosuite::core::ChannelExprSet g_customExpr;   // order 6: expression per channel
static std::string g_customSpec;                        // -P as given; parsed once --method is known

// Parses -P.  A pattern naming channels is order 6; so is any pattern under a _C6
// token: in a session where some groups use expressions the whole run is order 6
// and an older-form group was extracted as the expressions it computes, so it is
// read that way here too (the values are the same).
static void loadCustomPattern(const neurosuite::custody::MethodSpec& ms)
{
    if (g_customSpec.empty()) return;
    const char* pat = g_customSpec.c_str();
    if (sdiffSpecIsExpression(pat) || (ms.kind == 'C' && ms.order == 6))
        g_customExpr = parseSdiffExprsPerGroup(pat).at(0);
    else if (sdiffSpecUsesSets(pat)) g_customSets    = parseSdiffSets(pat);
    else                             g_customPartner = parseSdiffPairs(pat);
}

// The spatial operator in the form the shared core transform
// (neurosuite/core/stderiv_transform.hpp) takes.  Chosen exactly as
// process_extractspikes_stderiv's computeSDiff dispatches: reference sets, then
// partner map, then all-pairs -- a pattern that does not fit the group falls
// back to all-pairs there, and so it does here.
struct SpatialOperator {
    neurosuite::core::SdiffOrder order = neurosuite::core::SdiffOrder::AllPairs;
    std::vector<int> partner, setOff, setMem;
    const neurosuite::core::ChannelExprSet* expr = nullptr;
    const int* partnerPtr() const { return partner.empty() ? nullptr : partner.data(); }
    const int* setOffPtr()  const { return setOff.empty()  ? nullptr : setOff.data(); }
    const int* setMemPtr()  const { return setMem.empty()  ? nullptr : setMem.data(); }
};

static void die(const char* msg);

static SpatialOperator makeSpatialOperator(int nChanGrp)
{
    SpatialOperator op;
    if (!g_customExpr.empty()) {
        // Expressions name channels by position: refuse a group they do not fit,
        // as the extractor does, instead of realigning against all-pairs.
        std::string why;
        if (!g_customExpr.fits(nChanGrp, &why)) {
            fprintf(stderr, "process_alignspikes: -P %s\n", why.c_str());
            die("the -P expressions do not fit the group");
        }
        op.order = neurosuite::core::SdiffOrder::Expr;
        op.expr  = &g_customExpr;
    } else if (nChanGrp > 1 && (int)g_customSets.size() == nChanGrp) {
        op.order = neurosuite::core::SdiffOrder::CustomCar;
        op.setOff.push_back(0);
        for (const std::vector<int>& set : g_customSets) {
            op.setMem.insert(op.setMem.end(), set.begin(), set.end());
            op.setOff.push_back((int)op.setMem.size());
        }
    } else if (nChanGrp > 1 && (int)g_customPartner.size() == nChanGrp) {
        op.order   = neurosuite::core::SdiffOrder::Custom;
        op.partner = g_customPartner;
    }
    return op;
}

// ── Helpers ───────────────────────────────────────────────────────────────

static void die(const char* msg)
{
    fprintf(stderr, "process_alignspikes: %s\n", msg);
    exit(1);
}

// The .fil, or without one the recording filtered while it is read.
static FILE* openRecording(const std::string& path)
{
    FILE* f = neurosuite::core::openSignal(path);
    if (!f) exit(1);                                   // openSignal said why
    return f;
}

static FILE* xfopen(const char* path, const char* mode)
{
    FILE* f = fopen(path, mode);
    if (!f) {
        fprintf(stderr, "process_alignspikes: cannot open '%s'\n", path);
        exit(1);
    }
    return f;
}

// Parse comma-separated integer list into vector.
static std::vector<int> parseIntList(const char* s)
{
    std::vector<int> v;
    char* buf = strdup(s);
    char* p   = buf;
    char* tok;
    while ((tok = neurosuite::core::strsep(&p, ",")) != nullptr) {
        if (*tok) v.push_back(atoi(tok));
    }
    free(buf);
    return v;
}

// Every other .spk of this group -- <base>.spk.<token>.<group> for any method
// token, and the untagged <base>.spk.<group> -- except `aligned`.  The .res is
// shared by all methods, so once alignment rewrites it these no longer line up
// row for row with it and must be re-extracted.
static std::vector<std::string> otherSpkFiles(const std::string& base, int group,
                                              const std::string& aligned)
{
    namespace fs = std::filesystem;
    std::vector<std::string> out;
    const fs::path bp(base);
    const fs::path dir = bp.has_parent_path() ? bp.parent_path() : fs::path(".");
    const std::string stem   = bp.filename().string() + ".spk.";
    const std::string suffix = "." + std::to_string(group);
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        bool match = (name == stem + std::to_string(group));            // untagged
        if (!match && name.size() > stem.size() + suffix.size()
            && name.compare(0, stem.size(), stem) == 0
            && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            const std::string tok = name.substr(stem.size(),
                                                name.size() - stem.size() - suffix.size());
            match = (tok.find('.') == std::string::npos);                // <token>.<group>
        }
        if (!match) continue;
        std::error_code eq;
        if (fs::equivalent(it->path(), fs::path(aligned), eq)) continue;
        out.push_back(bp.has_parent_path() ? it->path().string() : name);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// ── Shift estimation ──────────────────────────────────────────────────────

/** Compute optimal alignment shift for one spike snippet (legacy path).
 *
 *  Bounded argmax of cross-channel energy E(t) = Σ_c |W[t,c]| over the
 *  search window [target − maxShift, target + maxShift], with parabolic
 *  sub-sample refinement.  Used when alignSigma ≤ 0.  For alignSigma > 0
 *  see computeShiftXcorr.
 *
 *  @param wav      Snippet data: layout [sample * nChan + chan], nSamp * nChan shorts.
 *  @param nChan    Channels in snippet (may be derivative channels for spkD).
 *  @param nSamp    Samples per snippet.
 *  @param target   Target peak sample index (0-based).
 *  @param maxShift Maximum allowed shift in either direction.
 *  @param score    Output: quality metric ∈ [0,1].  1 = energy all at target.
 *  @return         Integer shift δ (foundPeak − target).  0 if no improvement.
 */
static int computeShift(const short* wav,
                         int nChan, int nSamp, int target, int maxShift,
                         int nTopChan,
                         double* score)
{
    int lo = std::max(0, target - maxShift);
    int hi = std::min(nSamp - 1, target + maxShift);
    int wSz = hi - lo + 1;

    // ── Select top-K channels by absolute peak amplitude within the
    // search window.  Limiting the energy computation to the dominant
    // channels for this spike excludes collision/residual activity on
    // non-primary channels that would otherwise pull the alignment peak
    // away from the target unit's true peak position.
    //
    // nTopChan <= 0 or >= nChan disables the filter (uses all channels).
    std::vector<uint8_t> chanUse(nChan, 1);
    if (nTopChan > 0 && nTopChan < nChan) {
        std::vector<std::pair<int64_t,int>> chanAmp(nChan);
        for (int c = 0; c < nChan; ++c) {
            int64_t pk = 0;
            for (int t = lo; t <= hi; ++t) {
                const int64_t v = std::abs((int)wav[t * nChan + c]);
                if (v > pk) pk = v;
            }
            chanAmp[c] = {pk, c};
        }
        std::partial_sort(chanAmp.begin(),
                          chanAmp.begin() + nTopChan,
                          chanAmp.end(),
                          [](const auto& a, const auto& b){
                              return a.first > b.first;
                          });
        std::fill(chanUse.begin(), chanUse.end(), 0);
        for (int k = 0; k < nTopChan; ++k)
            chanUse[chanAmp[k].second] = 1;
    }

    // Energy per sample in window (dominant channels only)
    std::vector<int64_t> energy(wSz, 0);
    for (int t = lo; t <= hi; ++t) {
        int64_t e = 0;
        for (int c = 0; c < nChan; ++c)
            if (chanUse[c])
                e += std::abs((int)wav[t * nChan + c]);
        energy[t - lo] = e;
    }

    // Find peak
    int best = 0;
    for (int k = 1; k < wSz; ++k)
        if (energy[k] > energy[best]) best = k;

    // Parabolic sub-sample refinement
    double subPeak = lo + best;
    if (best > 0 && best < wSz - 1) {
        double a0 = (double)energy[best - 1];
        double a1 = (double)energy[best];
        double a2 = (double)energy[best + 1];
        double denom = 2.0 * (2.0*a1 - a0 - a2);
        if (denom > 1e-6) {
            double refined = (lo + best) - (a2 - a0) / denom;
            // Only accept if within bounds
            if (refined >= lo && refined <= hi)
                subPeak = refined;
        }
    }

    int intShift = (int)std::round(subPeak) - target;

    // Clamp to maxShift (parabolic refinement can only widen by rounding)
    if (intShift >  maxShift) intShift =  maxShift;
    if (intShift < -maxShift) intShift = -maxShift;

    // Quality score: fraction of total window energy at the found peak
    // normalised by the maximum possible (all energy at one sample).
    int64_t totalEnergy = 0;
    for (auto e : energy) totalEnergy += e;
    if (score) {
        if (totalEnergy > 0)
            *score = (double)energy[best] / (double)totalEnergy;
        else
            *score = 0.0;
    }

    return intShift;
}

/** Compute optimal alignment shift via circular cross-correlation against a
 *  stationary Gaussian template (alignSigma > 0 path).
 *
 *  Operates on the full nSamples window of the already-loaded spk/spkD
 *  snippet — does NOT re-read from .fil — and so saves the per-spike random
 *  read from disk that the legacy stderiv path needs.  The Gaussian template
 *  g[k] = exp(−(k − target)² / 2σ²) is precomputed once per group; the
 *  per-spike work is one O(nSamp²) circular dot product (≈1600 ops for
 *  nSamp = 40, trivial), one parabolic sub-sample fit, and a clamp to
 *  ±maxShift.
 *
 *  Why circular xcorr instead of weighted argmax: with a wide enough Gaussian
 *  the xcorr smooths over the bimodal energy distribution that the temporal
 *  first-difference produces in .spkD samples (energy lobes on either side of
 *  the original peak), so the discovered shift correctly tracks the raw
 *  peak position even when working in derivative space.  σ ≳ 1.5 samples is
 *  recommended for stderiv; smaller σ may discover a shift biased toward one
 *  of the lobes.
 *
 *  @param wav        Snippet [sample * nChan + chan], nSamp * nChan shorts
 *  @param nChan      Channels in snippet (may be derivative channels for spkD)
 *  @param nSamp      Samples per snippet
 *  @param target     Target peak sample index (Gaussian centre, 0-based)
 *  @param maxShift   Output clamp; |shift| ≤ maxShift  (set ≤ 0 to disable)
 *  @param nTopChan   Use only the N highest-amplitude channels for energy
 *                    (0 or >= nChan: all channels)
 *  @param gauss      Precomputed Gaussian template, length nSamp
 *  @param score      Output: peak xcorr / total xcorr ∈ [0,1] — depends on σ;
 *                    tune minScore alongside alignSigma.
 *  @return           Integer shift δ
 */
static int computeShiftXcorr(const short* wav,
                              int nChan, int nSamp, int target,
                              int maxShift, int nTopChan,
                              const double* gauss,
                              double* score)
{
    // `target` is the centre of `gauss` (precomputed by caller); not used
    // inside this function — kept in the signature for symmetry with
    // computeShift.
    (void)target;

    // Top-K channel selection — uses the full window for amplitude ranking
    // (no maxShift bound here; the Gaussian σ controls the effective window).
    std::vector<uint8_t> chanUse(nChan, 1);
    if (nTopChan > 0 && nTopChan < nChan) {
        std::vector<std::pair<int64_t,int>> chanAmp(nChan);
        for (int c = 0; c < nChan; ++c) {
            int64_t pk = 0;
            for (int t = 0; t < nSamp; ++t) {
                const int64_t v = std::abs((int)wav[t * nChan + c]);
                if (v > pk) pk = v;
            }
            chanAmp[c] = {pk, c};
        }
        std::partial_sort(chanAmp.begin(),
                          chanAmp.begin() + nTopChan,
                          chanAmp.end(),
                          [](const auto& a, const auto& b){
                              return a.first > b.first;
                          });
        std::fill(chanUse.begin(), chanUse.end(), 0);
        for (int k = 0; k < nTopChan; ++k)
            chanUse[chanAmp[k].second] = 1;
    }

    // Energy across the FULL window (selected channels only)
    std::vector<double> energy(nSamp, 0.0);
    for (int t = 0; t < nSamp; ++t) {
        int64_t e = 0;
        for (int c = 0; c < nChan; ++c)
            if (chanUse[c]) e += std::abs((int)wav[t * nChan + c]);
        energy[t] = (double)e;
    }

    // Circular cross-correlation R[d] = Σ_t E[t] · g[(t − d) mod N].
    // gauss is centred at `target`, so g[(t−d) mod N] is a Gaussian centred
    // (in the t-axis) at t = target + d.  R[d] is therefore maximised at the
    // d* that places the Gaussian peak over E's dominant mass:
    //     d* = (sample where E is concentrated) − target = signed shift.
    std::vector<double> R(nSamp, 0.0);
    for (int d = 0; d < nSamp; ++d) {
        double r = 0.0;
        for (int t = 0; t < nSamp; ++t) {
            int idx = t - d;
            if (idx < 0) idx += nSamp;     // guaranteed nSamp + idx > 0 since d < nSamp
            r += energy[t] * gauss[idx];
        }
        R[d] = r;
    }

    // Argmax; if R is all-zero (silent snippet) return 0 — no information.
    double rMax = R[0];
    int dStar = 0;
    for (int d = 1; d < nSamp; ++d)
        if (R[d] > rMax) { rMax = R[d]; dStar = d; }
    if (rMax <= 0.0) {
        if (score) *score = 0.0;
        return 0;
    }

    // Parabolic refinement using circular neighbours of dStar.  Shift is
    // signed in (−N/2, +N/2]; for d in (N/2, N) we treat as (d − N).
    int dPrev = (dStar - 1 + nSamp) % nSamp;
    int dNext = (dStar + 1) % nSamp;
    double a0 = R[dPrev], a1 = R[dStar], a2 = R[dNext];
    double delta = 0.0;
    double denom = 2.0 * (2.0*a1 - a0 - a2);
    if (denom > 1e-9) {
        double off = (a2 - a0) / denom;
        if (off > -1.0 && off < 1.0) delta = off;
    }
    double dContinuous = (double)dStar + delta;
    if      (dContinuous >= (double)nSamp) dContinuous -= nSamp;
    else if (dContinuous <  0.0)           dContinuous += nSamp;

    double signedShift = (dContinuous > nSamp / 2.0)
        ? dContinuous - (double)nSamp
        : dContinuous;

    int outShift = (int)std::round(signedShift);
    if (maxShift > 0) {
        if (outShift >  maxShift) outShift =  maxShift;
        if (outShift < -maxShift) outShift = -maxShift;
    }

    // Score: peak xcorr / total xcorr.  The absolute scale of this depends on
    // σ (sharper Gaussian ⇒ higher peak fraction even on flat energy), so
    // recalibrate minScore when alignSigma changes.
    if (score) {
        double rTotal = 0.0;
        for (auto v : R) rTotal += v;
        *score = (rTotal > 0.0) ? (R[dStar] / rTotal) : 0.0;
    }
    return outShift;
}

// ── Main ──────────────────────────────────────────────────────────────────

static void usage(const char* prog)
{
    fprintf(stderr,
        "Usage: %s [options] basename electrodeGroup\n"
        "  -n nTotalChannels   Total channels in .fil\n"
        "  -c channelList      Comma-separated channel IDs (e.g. 0,1,2,3)\n"
        "  -w nSamples         Samples per spike waveform\n"
        "  -p peakSampleIndex  Target peak position (1-based)\n"
        "  -m maxShift         Maximum shift in samples [default: 3]\n"
        "  --stderiv           Process .spkD.N with SDIFF_ALLPAIRS re-extraction\n"
        "  -P PATTERN          Custom spatial pattern for this group, matching the\n"
        "                      session's sdiffPairs: 'a-b,...' (order 4) or\n"
        "                      'a-b+c,...' (order 5), or expressions over c0, c1, ...\n"
        "                      (order 6).  Required for a _C method so\n"
        "                      re-extraction reproduces the .spk's own transform.\n"
        "  --min-score f       Minimum energy score to accept shift [default: 0.0]\n"
        "  --top-channels N    Use only the N highest-amplitude channels per spike\n"
        "                      for alignment energy (excludes collision/noise on\n"
        "                      low-amplitude channels) [default: 0 = use all]\n"
        "  --align-sigma s     Std (in samples) of a stationary Gaussian template;\n"
        "                      when > 0, alignment shift is found by circular\n"
        "                      cross-correlation of the per-spike energy with\n"
        "                      this Gaussian over the FULL nSamples window,\n"
        "                      operating on the existing .spk.N / .spkD.N\n"
        "                      snippet (no .fil read for discovery).  σ ≳ 1.5\n"
        "                      bridges the bimodal energy of .spkD waveforms.\n"
        "                      ≤ 0 falls back to the legacy bounded-argmax path\n"
        "                      [default: 0.0]\n"
        "  -v                  Verbose\n"
        "  -h                  This help\n",
        prog);
}

int main(int argc, char* argv[])
{
    // ── Parse arguments ───────────────────────────────────────────────────
    int         nTotalChannels = 0;
    std::string channelListStr;
    int         nSamples       = 0;
    int         peakSampleIdx  = -1;  // 0-based after conversion
    int         maxShift       = 3;
    std::string method         = "standard";  // chain-of-custody method tag
    double      minScore       = 0.0;
    int         nTopChan       = 0;   // 0 = use all channels (legacy behaviour)
    double      alignSigma     = 0.0; // ≤ 0 = legacy bounded-argmax; > 0 = circular xcorr
    bool        verbose        = false;
    std::string basename;
    int         electrodeGroup = 0;

    for (int i = 1; i < argc; ) {
        const char* a = argv[i];
        if (strcmp(a, "-h") == 0) { usage(argv[0]); return 0; }
        else if (strcmp(a, "-n") == 0 && i+1 < argc)
            nTotalChannels = atoi(argv[++i]);
        else if (strcmp(a, "-c") == 0 && i+1 < argc)
            channelListStr = argv[++i];
        else if (strcmp(a, "-w") == 0 && i+1 < argc)
            nSamples = atoi(argv[++i]);
        else if (strcmp(a, "-p") == 0 && i+1 < argc)
            peakSampleIdx = atoi(argv[++i]) - 1; // convert 1-based to 0-based
        else if (strcmp(a, "-m") == 0 && i+1 < argc)
            maxShift = atoi(argv[++i]);
        else if (strcmp(a, "--method") == 0 && i+1 < argc)
            method = argv[++i];
        else if (strcmp(a, "--stderiv") == 0)
            method = "stderiv";          // deprecated alias for --method stderiv
        else if (strcmp(a, "-P") == 0 && i + 1 < argc) {
            // Custom spatial pattern for THIS group, same grammar as the
            // extractor's -P (a-b,... partner map, or a-b+c,... reference sets).
            g_customSpec = argv[++i];           // parsed by loadCustomPattern
        }
        else if (strcmp(a, "--min-score") == 0 && i+1 < argc)
            minScore = atof(argv[++i]);
        else if (strcmp(a, "--top-channels") == 0 && i+1 < argc)
            nTopChan = atoi(argv[++i]);
        else if (strcmp(a, "--align-sigma") == 0 && i+1 < argc)
            alignSigma = atof(argv[++i]);
        else if (strcmp(a, "-v") == 0)
            verbose = true;
        else if (a[0] != '-') {
            if (basename.empty()) basename = a;
            else electrodeGroup = atoi(a);
        }
        ++i;
    }

    // ── Validate ──────────────────────────────────────────────────────────
    if (basename.empty())       die("missing session basename");
    if (electrodeGroup <= 0)    die("missing or invalid electrode group number");
    if (nTotalChannels <= 0)    die("missing or invalid -n (total channel count)");
    if (channelListStr.empty()) die("missing -c (channel list)");
    if (nSamples <= 0)          die("missing or invalid -w (samples per waveform)");
    if (peakSampleIdx < 0)      die("missing or invalid -p (peak sample index)");
    if (peakSampleIdx >= nSamples) die("-p peak index >= waveform length");

    std::vector<int> chanList = parseIntList(channelListStr.c_str());
    const int nChanGrp = (int)chanList.size();
    if (nChanGrp == 0) die("empty channel list");
    for (int c : chanList)
        if (c < 0 || c >= nTotalChannels) die("channel ID out of range");

    if (maxShift <= 0) die("-m maxShift must be > 0");
    if (maxShift >= nSamples) die("-m maxShift >= nSamples; waveform too short");

    // File paths (chain-of-custody: <base>.<type>.<method>.<grp>).
    // `stderiv` gates the SDIFF_ALLPAIRS re-extraction on transformed waveforms.
    // Family test, not equality: a suffixed token (stderiv_S3) is still stderiv, and
    // == "stderiv" reported it as raw -- the .spk would then be treated as
    // untransformed and re-extracted without the derivative.
    const neurosuite::custody::MethodSpec ms =
        neurosuite::custody::parseMethodToken(method);
    const bool stderiv          = (ms.family == "stderiv");
    loadCustomPattern(ms);
    // ...but this binary only knows SDIFF_ALLPAIRS.  It has no -P, so it cannot
    // reproduce a custom sdiffPairs pattern, and it cannot apply first-difference or
    // Laplacian either.  Aligning anyway would re-extract with a transform the .spk
    // was never built with, silently.  Refuse instead.
    if (stderiv && ms.kind == 'C'
        && g_customPartner.empty() && g_customSets.empty() && g_customExpr.empty()) {
        fprintf(stderr, "process_alignspikes: method %s applies a custom sdiffPairs "
                        "pattern, but no -P was given; re-extraction would use "
                        "SDIFF_ALLPAIRS and misalign the waveforms.\n", method.c_str());
        die("missing -P for a custom-pattern method");
    }
    // A pattern's own grammar fixes the order (sets => 5, partners => 4); refuse a
    // token that claims the other one rather than transform against the wrong rule.
    if (stderiv && ms.kind == 'C') {
        const int impliedOrder = !g_customExpr.empty() ? 6 : g_customSets.empty() ? 4 : 5;
        if (ms.order != impliedOrder) {
            fprintf(stderr, "process_alignspikes: method %s states order %d but the "
                            "-P pattern implies order %d.\n",
                    method.c_str(), ms.order, impliedOrder);
            die("method order disagrees with the -P pattern");
        }
    }
    if (stderiv && ms.kind == 'S' && ms.order != 3) {
        fprintf(stderr, "process_alignspikes: method %s is spatial order %d; this "
                        "aligner re-extracts with SDIFF_ALLPAIRS (order 3) only.\n",
                method.c_str(), ms.order);
        die("unsupported spatial order for re-extraction alignment");
    }
    const SpatialOperator op = makeSpatialOperator(nChanGrp);

    // Spike times are method-independent: ONE .res per group serves every method,
    // and detection may have run under a different token than this alignment
    // (detect at stderiv, extract+align at stderiv_C5).  resolve() only walks
    // method -> standard -> untagged and would miss it; resolveAny scans every
    // method-tagged copy.  The .spk stays on resolve() deliberately -- falling back
    // across methods there would align raw waveforms for a stderiv request.
    // The group's files under its base, the .fil at the session's (databank.hpp: they differ
    // in a units session).  basename is the session's base.
    const neurosuite::databank::Session session = neurosuite::databank::sessionOfBase(basename);
    if (!session.ok) die((basename + ": " + session.problem).c_str());
    const std::string groupBase = session.groupBase(electrodeGroup);
    const std::string resPath   = neurosuite::custody::resolveAny(groupBase, "res", electrodeGroup, method).path;
    const std::string spkPath   = neurosuite::custody::resolve(groupBase, "spk", electrodeGroup, method).path;
    const std::string filPath   = neurosuite::custody::sessionPath(session.base(), "fil");

    if (verbose) {
        fprintf(stderr, "process_alignspikes:\n");
        fprintf(stderr, "  session       = %s\n", basename.c_str());
        fprintf(stderr, "  group         = %d\n", electrodeGroup);
        fprintf(stderr, "  stderiv       = %s\n", stderiv ? "yes" : "no");
        fprintf(stderr, "  nTotalChan    = %d\n", nTotalChannels);
        fprintf(stderr, "  nChanGrp      = %d\n", nChanGrp);
        fprintf(stderr, "  nSamples      = %d\n", nSamples);
        fprintf(stderr, "  peakSampleIdx = %d (0-based)\n", peakSampleIdx);
        fprintf(stderr, "  maxShift      = %d samples\n", maxShift);
        fprintf(stderr, "  minScore      = %.2f\n", minScore);
        fprintf(stderr, "  nTopChan      = %d%s\n", nTopChan,
                (nTopChan <= 0 || nTopChan >= static_cast<int>(chanList.size()))
                    ? " (all channels)" : "");
        fprintf(stderr, "  alignSigma    = %.3f%s\n", alignSigma,
                (alignSigma > 0.0)
                    ? " (circular xcorr on snippets)"
                    : " (legacy bounded argmax)");
        fprintf(stderr, "  spk file      = %s\n", spkPath.c_str());
        fprintf(stderr, "  res file      = %s\n", resPath.c_str());
        fprintf(stderr, "  fil file      = %s\n", filPath.c_str());
    }

    // ── Read .res.N ───────────────────────────────────────────────────────
    FILE* resF = xfopen(resPath.c_str(), "rb");
    neurosuite::core::fseek64(resF, 0, SEEK_END);
    const std::int64_t resSize  = neurosuite::core::ftell64(resF);
    const int   nSpikes  = (int)(resSize / sizeof(int64_t));
    neurosuite::core::fseek64(resF, 0, SEEK_SET);

    std::vector<int64_t> resTs(nSpikes);
    if (nSpikes > 0 && fread(resTs.data(), sizeof(int64_t), nSpikes, resF) != (size_t)nSpikes)
        die("short read on .res file");
    fclose(resF);

    if (nSpikes == 0) {
        fprintf(stderr, "process_alignspikes: group %d has 0 spikes — nothing to do\n",
                electrodeGroup);
        return 0;
    }
    if (verbose)
        fprintf(stderr, "  nSpikes       = %d\n", nSpikes);

    // ── Read .spk.N into memory ───────────────────────────────────────────
    const int   elemsPerSpike = nSamples * nChanGrp;
    const std::int64_t spkExpected   = (std::int64_t)nSpikes * elemsPerSpike * sizeof(short);

    FILE* spkF = xfopen(spkPath.c_str(), "rb");
    neurosuite::core::fseek64(spkF, 0, SEEK_END);
    const std::int64_t spkSize = neurosuite::core::ftell64(spkF);
    if (spkSize != spkExpected) {
        fprintf(stderr,
                "process_alignspikes: %s size %lld does not match expected %lld "
                "(%d spikes × %d samp × %d chan × 2 bytes)\n",
                spkPath.c_str(), (long long)spkSize, (long long)spkExpected,
                nSpikes, nSamples, nChanGrp);
        const std::int64_t rowBytes = (std::int64_t)elemsPerSpike * (std::int64_t)sizeof(short);
        if (spkSize < spkExpected && spkSize % rowBytes == 0)
            fprintf(stderr,
                    "process_alignspikes: the .spk has %lld rows for %d spike times.  "
                    "ndm_extractspikes (-R) writes no row for a spike whose window "
                    "starts before sample 1 or runs past the end of the .fil, so the "
                    "rows can no longer be matched to %s.  Remove those spike times "
                    "from the .res (or re-detect) and re-extract before aligning.\n",
                    (long long)(spkSize / rowBytes), nSpikes, resPath.c_str());
        fclose(spkF);
        exit(1);
    }
    neurosuite::core::fseek64(spkF, 0, SEEK_SET);

    std::vector<short> spkBuf((size_t)nSpikes * elemsPerSpike);
    if (fread(spkBuf.data(), sizeof(short), spkBuf.size(), spkF) != spkBuf.size())
        die("short read on .spk file");
    fclose(spkF);

    // ── Compute shifts ────────────────────────────────────────────────────
    //
    // Discovery has two paths, switched on alignSigma:
    //
    //   (A) alignSigma > 0   "xcorr on snippet" path.
    //       Spikes are already coarsely aligned by detection, so the true
    //       peak is somewhere inside the existing nSamples window.  We
    //       compute per-sample energy E(t) = Σ_c |W[t,c]| over the FULL
    //       nSamples window directly from spkBuf, then circular-xcorr E
    //       against a stationary Gaussian g[k] = exp(−(k−target)²/2σ²)
    //       precomputed once.  argmax_d R[d] (with parabolic sub-sample
    //       refinement) IS the signed shift.  No .fil read for either mode.
    //
    //       For .spkD samples the temporal first-difference produces energy
    //       lobes on either side of the original peak with a dip in the
    //       middle; a wide enough Gaussian (σ ≳ 1.5 samples) bridges the
    //       lobes and the xcorr peak still lands at the original peak.
    //       Tighter σ may bias toward one of the lobes.
    //
    //   (B) alignSigma ≤ 0   legacy bounded-argmax path.
    //       Raw mode: argmax over [target−maxShift, target+maxShift] on the
    //       spkBuf snippet directly.
    //       Stderiv mode: re-read each spike's window from .fil, apply
    //       the spatial operator only (no temporal diff) to produce a peak-aligned
    //       signal, then bounded argmax.  Avoids the .spkD double-lobe
    //       problem at the cost of one random .fil read per spike.
    //
    // After discovery, the re-extraction phase (below) reads the .fil at
    // extTs = resTs + shift and writes new spk/spkD samples using exactly
    // the same waveform-formation logic as ndm_extractspikes (raw passthrough,
    // or for the stderiv family the spatial operator + temporal first-difference,
    // through the same core functions the extractor's arithmetic is pinned to).
    std::vector<int>    shifts(nSpikes, 0);
    std::vector<double> scores(nSpikes, 0.0);
    int nToRextract = 0;
    int nEdgeRefused = 0;   // shifts refused because the window would leave the .fil

    // Precompute the stationary Gaussian template for path (A).
    std::vector<double> gauss;
    if (alignSigma > 0.0) {
        gauss.resize((size_t)nSamples);
        const double inv2s2 = 1.0 / (2.0 * alignSigma * alignSigma);
        for (int k = 0; k < nSamples; ++k) {
            const double dk = (double)(k - peakSampleIdx);
            gauss[(size_t)k] = std::exp(-dk * dk * inv2s2);
        }
    }

    if (alignSigma > 0.0) {
        // Path A: circular xcorr on existing spk/spkD snippets — no .fil read.
        for (int i = 0; i < nSpikes; ++i) {
            const short* wav = spkBuf.data() + (size_t)i * elemsPerSpike;
            double sc = 0.0;
            int sh = computeShiftXcorr(wav, nChanGrp, nSamples, peakSampleIdx,
                                       maxShift, nTopChan, gauss.data(), &sc);
            scores[i] = sc;
            if (sc >= minScore) {
                shifts[i] = sh;
                if (sh != 0) ++nToRextract;
            }
        }
    } else if (!stderiv) {
        // Path B (raw): bounded argmax on spkBuf directly.
        for (int i = 0; i < nSpikes; ++i) {
            const short* wav = spkBuf.data() + (size_t)i * elemsPerSpike;
            double sc = 0.0;
            int  sh = computeShift(wav, nChanGrp, nSamples, peakSampleIdx,
                                    maxShift, nTopChan, &sc);
            scores[i] = sc;
            if (sc >= minScore) {
                shifts[i] = sh;
                if (sh != 0) ++nToRextract;
            }
        }
    } else {
        // Path B (stderiv): read .fil and apply the spatial operator only.
        FILE* filShift = openRecording(filPath);
        neurosuite::core::fseek64(filShift, 0, SEEK_END);
        const std::int64_t filShiftSize = neurosuite::core::ftell64(filShift);
        neurosuite::core::fseek64(filShift, 0, SEEK_SET);

        const int   rawElems  = nSamples * nTotalChannels;
        const std::int64_t rawBytes  = (std::int64_t)rawElems * sizeof(short);
        std::vector<short> rawWin(rawElems);
        std::vector<short> sdiffWin((size_t)nSamples * nChanGrp, 0);
        std::vector<double> rowD((size_t)nChanGrp);
        std::int64_t filShiftPos = 0;

        std::vector<int> order(nSpikes);
        std::iota(order.begin(), order.end(), 0);
        std::sort(order.begin(), order.end(), [&](int a, int b){
            return resTs[a] < resTs[b];
        });

        for (int oi = 0; oi < nSpikes; ++oi) {
            const int i = order[oi];
            const int64_t winStart = resTs[i] - peakSampleIdx;
            if (winStart < 0) continue;
            const std::int64_t fileOff = winStart * (std::int64_t)nTotalChannels * (std::int64_t)sizeof(short);
            if (fileOff + rawBytes > filShiftSize) continue;

            if (fileOff != filShiftPos) {
                neurosuite::core::fseek64(filShift, fileOff, SEEK_SET);
                filShiftPos = fileOff;
            }
            if (fread(rawWin.data(), sizeof(short), rawElems, filShift) != (size_t)rawElems)
                continue;
            filShiftPos += rawBytes;

            // Apply the spatial operator only (no temporal diff) to get the
            // sdiff signal, rounded and clamped as the extractor does.
            for (int s = 0; s < nSamples; ++s) {
                const short* frame = rawWin.data() + s * nTotalChannels;
                for (int ci = 0; ci < nChanGrp; ++ci)
                    rowD[ci] = (double)frame[chanList[ci]];
                for (int ci = 0; ci < nChanGrp; ++ci)
                    sdiffWin[(size_t)s * nChanGrp + ci] = neurosuite::core::clampToInt16(
                        neurosuite::core::spatialDeriv(op.order, rowD.data(), ci, nChanGrp,
                                                       op.partnerPtr(), op.setOffPtr(),
                                                       op.setMemPtr(), op.expr));
            }

            double sc = 0.0;
            int sh = computeShift(sdiffWin.data(), nChanGrp, nSamples,
                                  peakSampleIdx, maxShift, nTopChan, &sc);
            scores[i] = sc;
            if (sc >= minScore) {
                shifts[i] = sh;
                if (sh != 0) ++nToRextract;
            }
        }
        fclose(filShift);
    }

    if (verbose)
        fprintf(stderr, "  spikes to re-extract = %d / %d (%.1f%%)\n",
                nToRextract, nSpikes, 100.0 * nToRextract / nSpikes);

    // ── Re-extract shifted spikes from .fil ───────────────────────────────
    if (nToRextract > 0) {
        FILE* filF = openRecording(filPath);

        // Window geometry and transform, exactly as the extractor cuts them
        // (shared core: neurosuite/core/spike_extract.hpp).
        neurosuite::core::SpikeWindowSpec spec;
        spec.nSamp           = nSamples;
        spec.peakSample      = peakSampleIdx;
        spec.totalNbChannels = nTotalChannels;
        spec.groupChannels   = chanList.data();
        spec.nChan           = nChanGrp;
        spec.applyTransform  = stderiv;
        spec.order           = op.order;
        spec.partner         = op.partnerPtr();
        spec.setOff          = op.setOffPtr();
        spec.setMem          = op.setMemPtr();
        spec.expr            = op.expr;

        // A stderiv .spk exists in two conventions that differ only in sample 0
        // of each window: seeded with the spatial derivative of the sample
        // before the window (ndm_extractspikes -R today) or with 0 (the
        // detection pass and older extractors).  Unshifted spikes keep the
        // file's form, so the re-cut ones must follow the same convention or
        // one .spk ends up mixing both.
        if (stderiv) {
            const neurosuite::core::StderivSeeding conv =
                neurosuite::core::detectStderivSeeding(
                    filF, nSpikes, spec,
                    [&](int64_t i) { return resTs[(size_t)i]; },
                    [&](int64_t i, int ci) {
                        return spkBuf[(size_t)i * elemsPerSpike + (size_t)ci]; });
            spec.seedFromPrevious = (conv != neurosuite::core::StderivSeeding::Zero);
            fprintf(stderr, "process_alignspikes group %d: stderiv .spk seed convention: %s\n",
                    electrodeGroup,
                    conv == neurosuite::core::StderivSeeding::Previous
                        ? "previous sample"
                    : conv == neurosuite::core::StderivSeeding::Zero
                        ? "zero (older extractor)"
                        : "undetermined, using previous sample (ndm_extractspikes)");
        }

        neurosuite::core::fseek64(filF, 0, SEEK_END);
        const int64_t filSamples =
            (int64_t)neurosuite::core::ftell64(filF) / ((int64_t)nTotalChannels * (int64_t)sizeof(short));

        // Shifted spikes in file order (extractSpikeWindows needs
        // non-decreasing times; it streams the .fil with one forward cursor).
        //
        // A shift is applied only if its window lies where ndm_extractspikes
        // (-R) would cut it: starting at sample 1 or later (it needs the sample
        // before the window for the stderiv seed) and ending inside the file.
        // -R writes no row for any other window, so a later re-extraction at
        // the aligned .res would produce fewer rows than .res -- the spike is
        // left unshifted instead.  Raw windows follow the same rule so the two
        // families agree on which spikes move.
        std::vector<int> relist;
        relist.reserve(nToRextract);
        for (int i = 0; i < nSpikes; ++i) {
            if (shifts[i] == 0) continue;
            const int64_t winStart = resTs[i] + shifts[i] - peakSampleIdx;
            if (winStart < 1 || winStart + nSamples > filSamples) {
                if (verbose)
                    fprintf(stderr,
                            "  warning: spike %d at ts=%lld shift=%d would move its "
                            "window off the .fil (start < 1 or past the end); "
                            "left unshifted\n",
                            i, (long long)resTs[i], shifts[i]);
                shifts[i] = 0;
                ++nEdgeRefused;
                continue;
            }
            relist.push_back(i);
        }
        std::sort(relist.begin(), relist.end(), [&](int a, int b) {
            return resTs[a] + shifts[a] < resTs[b] + shifts[b];
        });

        int64_t nOutside = 0;
        const int64_t nCut = neurosuite::core::extractSpikeWindows(
            filF, (int64_t)relist.size(), spec,
            [&](int64_t k) {
                const int i = relist[(size_t)k];
                return resTs[i] + shifts[i];
            },
            [&](int64_t k, const int16_t* row) {
                std::memcpy(spkBuf.data() + (size_t)relist[(size_t)k] * elemsPerSpike,
                            row, (size_t)elemsPerSpike * sizeof(short));
            },
            &nOutside);
        fclose(filF);
        if (nCut != (int64_t)relist.size() || nOutside != 0)
            die("re-extraction from .fil failed");
    }

    // ── Sort output order by extTs = resTs[i] + shifts[i] ─────────────────
    // The .spk.N file must be in ascending temporal order matching .res.N.
    // If any shift is non-zero the order may differ from the original.
    std::vector<int> sortOrder(nSpikes);
    std::iota(sortOrder.begin(), sortOrder.end(), 0);
    std::stable_sort(sortOrder.begin(), sortOrder.end(),
        [&](int a, int b) {
            return (resTs[a] + shifts[a]) < (resTs[b] + shifts[b]);
        });

    // Count reordered spikes
    int nReordered = 0;
    for (int j = 0; j < nSpikes; ++j)
        if (sortOrder[j] != j) ++nReordered;

    // ── Write updated .spk.N atomically (write to .tmp, rename) ───────────
    const std::string spkTmp = spkPath + ".aligntmp";
    FILE* outF = xfopen(spkTmp.c_str(), "wb");
    for (int j = 0; j < nSpikes; ++j) {
        const int i = sortOrder[j];
        if (fwrite(spkBuf.data() + (size_t)i * elemsPerSpike,
                   sizeof(short), elemsPerSpike, outF) != (size_t)elemsPerSpike) {
            fclose(outF);
            remove(spkTmp.c_str());
            die("write error on .spk output");
        }
    }
    fclose(outF);

    if (!neurosuite::core::replaceFile(spkTmp, spkPath)) {
        remove(spkTmp.c_str());
        die("rename of .spk.aligntmp failed");
    }

    // ── Archive original .res, then write updated .res atomically ─────────
    // Klusters' nudge — and any other tool that re-reads .fil at the .res
    // offset to reconstruct the spike window — assumes
    //
    //     .spk[i] peak  ≡  .fil at file-sample .res[i]
    //
    // i.e. .res[i] is the file sample where the peak of .spk[i] resides.
    // Before alignment this holds (canonical extractspikes writes the
    // refined-peak position to .res; see process_extractspikes_stderiv
    // line 1456).  After alignment the .spk[i] peak is at extTs[i] =
    // resTs[i] + shifts[i], so .res must be updated to match — otherwise
    // every downstream tool that re-extracts from .fil reads a window
    // that is shifts[i] samples off from the actual peak.
    //
    // The pre-alignment .res is archived to .res.G.prealign so the
    // original detection-threshold timestamps can be recovered.  This
    // mirrors how the script archives stale .fet/.pca to .prealign.
    {
        const std::string resPrealign = resPath + ".prealign";
        // Best-effort copy (the file may already exist from a previous
        // invocation; we don't want to clobber the original archive).
        std::error_code existsEc;
        if (!std::filesystem::exists(resPrealign, existsEc)) {
            FILE* aIn  = fopen(resPath.c_str(),     "rb");
            FILE* aOut = fopen(resPrealign.c_str(), "wb");
            bool copied = aIn && aOut;
            if (copied) {
                std::vector<char> copyBuf(1 << 16);
                size_t n;
                while ((n = fread(copyBuf.data(), 1, copyBuf.size(), aIn)) > 0)
                    if (fwrite(copyBuf.data(), 1, n, aOut) != n) { copied = false; break; }
                if (ferror(aIn)) copied = false;
            }
            if (aIn)  fclose(aIn);
            if (aOut && !neurosuite::core::closeChecked(aOut)) copied = false;
            // Still best effort, but a short copy is not left behind: it would be taken for the
            // original times later.
            if (!copied) {
                std::remove(resPrealign.c_str());
                fprintf(stderr, "warning: could not keep the pre-align times %s; none kept\n", resPrealign.c_str());
            }
        }

        const std::string resTmp = resPath + ".aligntmp";
        FILE* resOutF = xfopen(resTmp.c_str(), "wb");
        for (int j = 0; j < nSpikes; ++j) {
            const int     i     = sortOrder[j];
            const int64_t newTs = resTs[i] + (int64_t)shifts[i];
            if (fwrite(&newTs, sizeof(int64_t), 1, resOutF) != 1) {
                fclose(resOutF);
                remove(resTmp.c_str());
                die("write error on .res output");
            }
        }
        fclose(resOutF);

        if (!neurosuite::core::replaceFile(resTmp, resPath)) {
            remove(resTmp.c_str());
            die("rename of .res.aligntmp failed");
        }
    }

    // ── Statistics ────────────────────────────────────────────────────────
    int nShifted = 0;
    int64_t sumAbsShift = 0;
    int minSh = INT_MAX, maxSh = INT_MIN;

    for (int i = 0; i < nSpikes; ++i) {
        if (shifts[i] != 0) {
            ++nShifted;
            sumAbsShift += std::abs(shifts[i]);
            if (shifts[i] < minSh) minSh = shifts[i];
            if (shifts[i] > maxSh) maxSh = shifts[i];
        }
    }

    fprintf(stderr,
            "process_alignspikes group %d: %d/%d spikes shifted "
            "(%.1f%%)  mean-abs=%.2f samp",
            electrodeGroup, nShifted, nSpikes,
            nSpikes > 0 ? 100.0 * nShifted / nSpikes : 0.0,
            nShifted > 0 ? (double)sumAbsShift / nShifted : 0.0);
    if (nShifted > 0)
        fprintf(stderr, "  range=[%+d,%+d]", minSh, maxSh);
    if (nReordered > 0)
        fprintf(stderr, "  reordered=%d", nReordered);
    if (nEdgeRefused > 0)
        fprintf(stderr, "  edge-refused=%d", nEdgeRefused);
    fprintf(stderr, "\n");
    if (nShifted > 0) {
        const std::vector<std::string> stale = otherSpkFiles(groupBase, electrodeGroup, spkPath);
        if (!stale.empty()) {
            std::string list;
            for (const std::string& f : stale) list += (list.empty() ? "" : ", ") + f;
            fprintf(stderr, "process_alignspikes: WARNING: the shared %s was rewritten; "
                            "these .spk no longer line up with it, re-extract them: %s\n",
                    resPath.c_str(), list.c_str());
        }
    }
    fprintf(stderr,
            "  NOTE: delete %s.fet%s%d and %s.pca%s%d then re-run "
            "process_pca%s\n",
            groupBase.c_str(), stderiv ? "D." : ".", electrodeGroup,
            groupBase.c_str(), stderiv ? "D." : ".", electrodeGroup,
            stderiv ? "_stderiv" : "");

    return 0;
}
