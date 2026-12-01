// pca_projection.hpp — PCA basis load + projection energy, the primitive shared
// by every spike-realignment path (klusters realignSpikes and — as a device
// mirror — pca_refine_cuda).
//
// Header-only and DEPENDENCY-FREE (std only; no Qt, no libneurosuite-core
// linkage), like custody.hpp, so the Qt apps and the standalone ndmanager-plugins
// binaries that do not link the core library can use it by #include alone.  Like
// the rest of the tree it is built as C++20 (doc/dev/STANDARDIZATION.md §2.9).
//
// This is the variance-neutral PCA-projection energy only.  The *policy* that
// consumes it — per-spike argmax (klusters --pca-refine) vs global-mean argmax
// (plugin Stage 2) vs RMS-centroid recenter — stays at the call site; see
// docs/pca-align-refine-behavioral-diff.md.
//
//   .pca / .pcaD file format — PCAE (the single canonical format):
//     header [int32]: magic = 0x50434145 ("PCAE"), version,
//       nChannels, data2use, nComponents, recShift, isCentered,
//       [v2+: method, nInputChannels]
//     then, BLOCK-WISE:
//       nCh × (data2use × double)           : per-channel means, ALWAYS present
//       nCh × (data2use × nComp × double)   : per-channel eigenvectors, col-major
//                                             (ev[k*data2use+u])
//     The means block is written unconditionally; `isCentered` governs only
//     whether the means are SUBTRACTED at projection time, not their presence.
//     Block-wise (all means, then all eigenvectors) is canonical: it is what
//     process_pca writes and what klusters / shadowcluster / KK read.

#ifndef NEUROSUITE_PCA_PROJECTION_HPP
#define NEUROSUITE_PCA_PROJECTION_HPP

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace neurosuite {
namespace core {

// Spatial-derivative order (the extractor's SdiffOrder, kept here so callers
// need not include the plugin header).
enum class SdiffOrder : int32_t { None = 0, First = 1, Laplacian = 2, AllPairs = 3,
                                  Custom = 4, CustomCar = 5,
                                  Expr = 6 };  // sdiffPairs as expressions (channel_expr.hpp)

// The transform a basis was trained against — a single explicit method rather
// than a (transform × order) cross-product, so an illegal combination cannot be
// encoded.  Stored in the PCAE header; every consumer applies exactly this.
//   Standard : raw waveform, no transform.
//   Sdiff*   : spatial derivative only (no temporal first-difference).
//   Stderiv* : spatial derivative + temporal first-difference (the clustering space).
// (Spatial order NONE is meaningful only as Standard, so it is not enumerated for
//  Sdiff/Stderiv; pure-temporal "Stderiv-none" is not a named pipeline method.)
enum class Method : int32_t {
    Standard         = 0,
    SdiffFirst       = 1,
    SdiffLaplacian   = 2,
    SdiffAllPairs    = 3,
    StderivFirst     = 4,
    StderivLaplacian = 5,
    StderivAllPairs  = 6,   // canonical (the YAML default)
    StderivCustom    = 7,   // per-group sdiffPairs partner map   (method stderiv_C4)
    StderivCustomCar = 8,   // per-group sdiffPairs reference sets (method stderiv_C5)
    StderivExpr      = 9,   // per-group sdiffPairs expressions    (method stderiv_C6)
};

inline bool methodValid(int32_t v) { return v >= 0 && v <= 9; }

// Spatial-derivative order a method applies.
inline SdiffOrder spatialOrder(Method m) {
    switch (m) {
        case Method::SdiffFirst:     case Method::StderivFirst:     return SdiffOrder::First;
        case Method::SdiffLaplacian: case Method::StderivLaplacian: return SdiffOrder::Laplacian;
        case Method::SdiffAllPairs:  case Method::StderivAllPairs:  return SdiffOrder::AllPairs;
        case Method::StderivCustom:                                 return SdiffOrder::Custom;
        case Method::StderivCustomCar:                              return SdiffOrder::CustomCar;
        case Method::StderivExpr:                                   return SdiffOrder::Expr;
        case Method::Standard:       default:                       return SdiffOrder::None;
    }
}

// Whether a method applies the temporal first-difference (stderiv vs sdiff/raw).
inline bool hasTemporalDiff(Method m) {
    return m == Method::StderivFirst || m == Method::StderivLaplacian
        || m == Method::StderivAllPairs || m == Method::StderivCustom
        || m == Method::StderivCustomCar || m == Method::StderivExpr;
}

// Chain-of-custody method tag for the filename / YAML cross-check.
inline const char* methodTag(Method m) {
    switch (m) {
        case Method::SdiffFirst: case Method::SdiffLaplacian: case Method::SdiffAllPairs:
            return "sdiff";
        case Method::StderivFirst: case Method::StderivLaplacian: case Method::StderivAllPairs:
        case Method::StderivCustom: case Method::StderivCustomCar: case Method::StderivExpr:
            return "stderiv";
        case Method::Standard: default:
            return "standard";
    }
}

struct PcaBasis {
    int    nCh = 0, data2use = 0, nComp = 0, recShift = 0;
    bool   centered = false;
    Method method = Method::Standard;  // transform the basis was trained against
    int    nInputChannels = 0;         // raw channels the transform consumes
                                       // (0 ⇒ == nCh, i.e. no channel drop)
    std::vector<std::vector<double>> means;  // [ch][data2use]
    std::vector<std::vector<double>> evec;   // [ch][data2use × nComp], col-major
    bool valid() const { return nCh > 0 && data2use > 0 && nComp > 0; }
    // Raw channels consumed by the transform: the stderiv all-pairs build drops
    // the trailing linearly-dependent channel, so nInputChannels = nCh + 1 there;
    // 0 means "no drop" (nInputChannels == nCh).
    int inputChannels() const { return nInputChannels > 0 ? nInputChannels : nCh; }
};

inline constexpr int32_t kPcaeMagic   = 0x50434145;  // "PCAE"
inline constexpr int32_t kPcaeVersion = 2;           // v2 adds method + nInputChannels

// Load a PCAE .pca / .pcaD basis.  Returns false on open / bad-magic /
// unsupported-version / bad-method / short-read.  Block-wise body: ALL
// per-channel means first (always present), then ALL per-channel eigenvectors.
// v1 files (no method) load as Standard with nInputChannels == nCh.
inline bool loadPca(const std::string& path, PcaBasis& pca) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    int32_t h[2];
    if (std::fread(h, 4, 2, f) != 2)        { std::fclose(f); return false; }
    if (h[0] != kPcaeMagic)                 { std::fclose(f); return false; }  // not PCAE
    const int32_t version = h[1];
    if (version != 1 && version != 2)       { std::fclose(f); return false; }  // unsupported
    // Common 5 fields: nChannels, data2use, nComponents, recShift, isCentered.
    int32_t core5[5];
    if (std::fread(core5, 4, 5, f) != 5)    { std::fclose(f); return false; }
    pca.nCh      = core5[0];
    pca.data2use = core5[1];
    pca.nComp    = core5[2];
    pca.recShift = core5[3];
    pca.centered = (core5[4] != 0);
    if (version == 2) {
        int32_t ext[2];                     // method, nInputChannels
        if (std::fread(ext, 4, 2, f) != 2)  { std::fclose(f); return false; }
        if (!methodValid(ext[0]))           { std::fclose(f); return false; }
        pca.method         = static_cast<Method>(ext[0]);
        pca.nInputChannels = ext[1];
    } else {                                // v1: no transform descriptor
        pca.method         = Method::Standard;
        pca.nInputChannels = 0;             // ⇒ == nCh
    }
    if (!pca.valid()) { std::fclose(f); return false; }
    const size_t d2u  = static_cast<size_t>(pca.data2use);
    const size_t evSz = d2u * static_cast<size_t>(pca.nComp);
    // The arrays the header asks for must be in the file: a damaged header is refused here,
    // before it can ask for gigabytes (each step divides, so nothing overflows).
    {
        std::error_code ec;
        const std::uintmax_t size = std::filesystem::file_size(path, ec);
        const long here = std::ftell(f);
        if (ec || here < 0 || size < static_cast<std::uintmax_t>(here)) { std::fclose(f); return false; }
        const std::uintmax_t doubles = (size - static_cast<std::uintmax_t>(here)) / 8;
        const std::uintmax_t perCh = doubles / static_cast<std::uintmax_t>(pca.nCh);
        if (d2u > perCh || static_cast<std::uintmax_t>(pca.nComp) > (perCh - d2u) / d2u)
        { std::fclose(f); return false; }
    }
    pca.means.assign(pca.nCh, std::vector<double>(d2u, 0.0));
    pca.evec.assign(pca.nCh, std::vector<double>(evSz, 0.0));
    for (int ch = 0; ch < pca.nCh; ++ch)
        if (std::fread(pca.means[ch].data(), 8, d2u, f) != d2u)
        { std::fclose(f); return false; }
    for (int ch = 0; ch < pca.nCh; ++ch)
        if (std::fread(pca.evec[ch].data(), 8, evSz, f) != evSz)
        { std::fclose(f); return false; }
    std::fclose(f);
    return true;
}

// Write a PCAE v2 .pca / .pcaD basis (the single canonical writer).  Layout is
// the exact inverse of loadPca; means are always emitted regardless of
// `centered`.  Returns false on open / short-write.
inline bool writePca(const std::string& path, const PcaBasis& pca) {
    if (!pca.valid()) return false;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const int32_t hdr[9] = {
        kPcaeMagic, kPcaeVersion,
        pca.nCh, pca.data2use, pca.nComp, pca.recShift, pca.centered ? 1 : 0,
        static_cast<int32_t>(pca.method), pca.inputChannels()
    };
    bool ok = (std::fwrite(hdr, 4, 9, f) == 9);
    const size_t d2u  = static_cast<size_t>(pca.data2use);
    const size_t evSz = d2u * static_cast<size_t>(pca.nComp);
    for (int ch = 0; ch < pca.nCh && ok; ++ch)
        ok = (std::fwrite(pca.means[ch].data(), 8, d2u, f) == d2u);
    for (int ch = 0; ch < pca.nCh && ok; ++ch)
        ok = (std::fwrite(pca.evec[ch].data(), 8, evSz, f) == evSz);
    std::fclose(f);
    return ok;
}
// PCA scores of a channel-major waveform (wf[ch*nSamp + t]) against the basis.
//
//   score[ch][k] = Sum_u ev[k*data2use + u] * ( x[recShift + sampleShift + u] - mu[u] )
//
// @p out receives chForPca * nComp scores, channel-major: out[ch*nComp + k].  It is
// resized to fit.  Returns the number of channels projected (min(pca.nCh, nChan)),
// or 0 if the basis is unusable.
//
// @p sampleShift slides the READ WINDOW along the waveform without touching the
// waveform or the file.  0 is the ordinary projection.
//
// SIGN, stated exactly because it is easy to get backwards and a mis-signed lag
// silently compares the wrong pair: sampleShift = +s reads samples s LATER, which
// yields the same scores as a waveform whose peak sits s samples EARLIER in its
// extraction window.  Sliding the window and moving the waveform are opposite
// operations.  The equality is exact -- the read is x[recShift + sampleShift + u],
// so sliding the index and shifting the samples are the same arithmetic and no
// interpolation is involved -- and it is asserted in the unit test.
//
// This exists because spikes are extracted at a detected peak and that alignment is
// not exact -- the realignment subsystem exists because of it -- so asking whether
// two clusters are one neuron is a question about a lag, not only about
// sample-for-sample identity.
//
// The bounds guard is what makes a shifted window safe: recShift + data2use <= nSamp
// is the header invariant for sampleShift == 0, but a shift can walk the window off
// either end, and those samples are SKIPPED rather than read.  Skipping is not free
// of meaning -- a score built from fewer samples is not on the same footing as a
// full one -- so a caller comparing scores across shifts must keep the usable window
// the same for every shift rather than letting each shift use whatever it can reach.
inline int pcaProjectScores(const int16_t* wfChannelMajor,
                            int nChan, int nSamp,
                            const PcaBasis& pca,
                            std::vector<double>& out,
                            int sampleShift = 0) {
    if (!pca.valid() || nChan < 1 || nSamp < 1) { out.clear(); return 0; }
    const int chForPca = std::min(pca.nCh, nChan);
    out.assign(static_cast<size_t>(chForPca) * pca.nComp, 0.0);
    for (int ch = 0; ch < chForPca; ++ch) {
        const std::vector<double>& mu = pca.means[ch];
        const std::vector<double>& ev = pca.evec[ch];
        for (int k = 0; k < pca.nComp; ++k) {
            double score = 0.0;
            for (int u = 0; u < pca.data2use; ++u) {
                const int sIdx = pca.recShift + sampleShift + u;
                if (sIdx < 0 || sIdx >= nSamp) continue;
                double x = static_cast<double>(wfChannelMajor[ch * nSamp + sIdx]);
                if (pca.centered) x -= mu[u];
                score += ev[static_cast<size_t>(k * pca.data2use + u)] * x;
            }
            out[static_cast<size_t>(ch) * pca.nComp + k] = score;
        }
    }
    return chForPca;
}

// PCA-projection energy: E = Sum_ch Sum_k score[ch][k]^2.
//
// Defined in terms of pcaProjectScores so the projection arithmetic exists once.
// It used to be written out here separately; two spellings of one computation
// is how things drift apart.
inline double pcaProjectionEnergy(const int16_t* wfChannelMajor,
                                  int nChan, int nSamp,
                                  const PcaBasis& pca,
                                  int sampleShift = 0) {
    std::vector<double> scores;
    pcaProjectScores(wfChannelMajor, nChan, nSamp, pca, scores, sampleShift);
    double energy = 0.0;
    for (double v : scores) energy += v * v;
    return energy;
}

} // namespace core
} // namespace neurosuite

#endif // NEUROSUITE_PCA_PROJECTION_HPP
