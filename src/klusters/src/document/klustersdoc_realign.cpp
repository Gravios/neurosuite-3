// klustersdoc_realign.cpp — KlustersDoc spike realignment and nudge.
//
// Part of the klustersdoc.cpp decomposition: this translation unit implements the
// in-GUI spike-realignment machinery of KlustersDoc — realignSpikes and its
// file-static helpers (parseRealignArgs/realignRmsRecenter), the pending-file lifecycle
// (initPendingFiles/stagePendingFiles/renewPendingAfterCommit), the waveform/correlogram
// cache invalidators, the cluster-membership checks, and nudgeClusterTimestamps.
//
// Mechanical relocation, no logic change.  Declarations remain in klustersdoc.h.
// Carries the same preamble as klustersdoc.cpp, which (via klustersdoc.h) pulls in
// neurosuite/core/pca_projection.hpp and stderiv_transform.hpp, plus
// klustersdoc_internal.h and the three custody using-declarations, so loadPca /
// applyStderivTransform and featureMethod/resolveFeature/stripFeatureSuffix resolve
// identically.  The seven file-static helpers are realign-only and move with it.
//
#include <algorithm>
#include <neurosuite/core/fileops.hpp>
#include <neurosuite/core/fileio64.hpp>
#include <functional>
#include <numeric>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cerrno>          // patch63 — saveDocument errno diagnostics
#include <cstring>         // patch63 — strerror
#include <vector>
#include <unordered_set>
#include <filesystem>
#include <system_error>
#include "filecommit.h"
#include "realign_pass.h"
#include "realignio.h"
#include "spkxcut.h"
#include "resorder.h"
#include <stdint.h>
#ifdef _OPENMP
#include <omp.h>            // CPU-fallback realign parallelisation
#endif
#include <QElapsedTimer>    // opt-in per-phase realign timing
#include <chrono>           // inter-cluster gap timestamp (steady_clock)
/***************************************************************************
                          klustersdoc.cpp  -  description
                             -------------------
    begin                : Mon Sep  8 12:06:21 EDT 2003
    copyright            : (C) 2003 by Lynn Hazan
    email                : lynn.hazan@myrealbox.com
 ***************************************************************************/

/***************************************************************************
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 3 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 ***************************************************************************/

// include files for Qt
#include <QDir>
#include <QFile>
#include <QWidget>
#include <QStringList>
#include <QString>
#include <QTimer>
#include <QDateTime>
#include <QApplication>

#include <QList>
#include <QMap>

#include <QEvent>
#include <QMessageBox>
#include <QDebug>
#include <QAction>
#include <QUrl>
#include <QRegularExpression>
#include <QTextStream>
#include <QFileInfo>

// application specific includes
#include "processwidget.h"
#include "klusters.h"
#include "klustersdoc.h"
#include "configuration.h"
#include "clusterlabel.h"
#include "klustersview.h"
#include <neurosuite/core/watershed2d.hpp>
#include "clusterview.h"
#include "klustersdoc.h"
#include "clusterpalette.h"
#include "types.h"
#include "parameteryamlmodifier.h"
#include <neurosuite/core/dipsplit.hpp>
#include "parameteryamlreader.h"
#include "sdiff_pairs.h"   // shared SDIFF_CUSTOM parser (noexit mode for the GUI)
#include "clusteruserinformation.h"

//C, C++ include files
//#define _LARGEFILE_SOURCE already defined in /usr/include/features.h
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <math.h>
#include <climits>


#include <neurosuite/core/neurofileio.h>  // variant-aware input resolution
#include <neurosuite/core/custody.hpp>     // shared chain-of-custody policy
#include <neurosuite/core/spike_extract.hpp>
#include "klustersdoc_internal.h"
#include "pca_row_projection.h"   // the single PCA projection kernel
#include "spkmemory.h"           // SpkMemoryCache::markWritten after in-place .spk writes

extern int nbUndo;

// Chain-of-custody path helpers now live in klustersdoc_internal.h so the split
// klustersdoc_*.cpp translation units share one definition instead of each
// carrying a private anonymous-namespace copy.  Pull the three names into this TU.
using klustersdoc_internal::SdiffPattern;
using klustersdoc_internal::featureMethod;
using klustersdoc_internal::methodIsStderiv;
using klustersdoc_internal::sdiffPatternForMethod;
using klustersdoc_internal::resolveFeature;
using klustersdoc_internal::stripFeatureSuffix;

// Seed for neurosuite::core::applyStderivTransform on a window re-cut from the
// .fil: the spatial derivative of the raw sample just before the window (byte
// offset `windowOff`), exactly as process_extractspikes_stderiv seeds every
// window.  Without it sample 0 of a re-cut stderiv waveform differs from what
// ndm_extractspikes wrote.  Returns nullptr (seed 0) for a window at the start
// of the file or if the row cannot be read.  Moves the file position; every
// caller seeks before its next read.
static const int16_t* readStderivSeed(FILE* fp, std::int64_t windowOff, int totalNbChan,
                                      const QList<int>& groupChannels,
                                      neurosuite::core::SdiffOrder order,
                                      const int* partner, const int* setOff,
                                      const int* setMem,
                                      std::vector<int16_t>& seedBuf,
                                      const neurosuite::core::ChannelExprSet* expr = nullptr)
{
    const std::int64_t rowBytes = static_cast<std::int64_t>(totalNbChan)
                         * static_cast<std::int64_t>(sizeof(short));
    if (!fp || windowOff < rowBytes) return nullptr;
    std::vector<int16_t> row(static_cast<size_t>(totalNbChan));
    if (neurosuite::core::fseek64(fp, windowOff - rowBytes, SEEK_SET) != 0
        || fread(row.data(), sizeof(short), row.size(), fp) != row.size())
        return nullptr;
    const int nChan = static_cast<int>(groupChannels.size());
    std::vector<int16_t> groupRow(static_cast<size_t>(nChan));
    for (int ci = 0; ci < nChan; ++ci)
        groupRow[static_cast<size_t>(ci)] = row[static_cast<size_t>(groupChannels[ci])];
    seedBuf.resize(static_cast<size_t>(nChan));
    neurosuite::core::stderivSeed(order, groupRow.data(), nChan, seedBuf.data(),
                                  partner, setOff, setMem, expr);
    return seedBuf.data();
}

// Whether an existing stderiv .spk was written with windows seeded from the
// previous sample (ndm_extractspikes since the detect/extract split) or with
// seed 0 (the older single-pass extractor).  Spikes re-cut into that file, and
// features projected onto the basis fit on it, must follow the same convention.
// `storedSample0At(i, ci)` is the stored sample 0 of spike i on group channel ci;
// `timestampAt(i)` its time.  Unknown (too few spikes, unreadable .fil, mixed
// file) keeps the current extractor's convention.
template <class TimestampAt, class StoredSample0At>
static neurosuite::core::StderivSeeding detectSpkSeeding(
        const QString& filPath, int totalNbChan, const QList<int>& groupChannels,
        int nSamp, int peakSamp0, neurosuite::core::SdiffOrder order,
        const int* partner, const int* setOff, const int* setMem,
        const neurosuite::core::ChannelExprSet* expr,
        int64_t nSpikes, TimestampAt timestampAt, StoredSample0At storedSample0At)
{
    std::vector<int> chans(groupChannels.begin(), groupChannels.end());
    neurosuite::core::SpikeWindowSpec spec;
    spec.nSamp = nSamp; spec.peakSample = peakSamp0;
    spec.totalNbChannels = totalNbChan;
    spec.groupChannels = chans.data(); spec.nChan = static_cast<int>(chans.size());
    spec.applyTransform = true; spec.order = order;
    spec.partner = partner; spec.setOff = setOff; spec.setMem = setMem; spec.expr = expr;
    FILE* fp = fopen(filPath.toLocal8Bit().constData(), "rb");
    if (!fp) return neurosuite::core::StderivSeeding::Unknown;
    const auto r = neurosuite::core::detectStderivSeeding(fp, nSpikes, spec,
                                                          timestampAt, storedSample0At);
    fclose(fp);
    return r;
}


// Re-cut ONE window from the recording at raw start sample `startSample` (the
// window's first sample, timestamp - peak), through the extraction kernel, so a
// window cut here is byte-identical to one the extractor or a sync cut -- plain or
// super-sampled (spec.supersample, `phase` the spike's sub-sample phase in ticks),
// transformed or not.  Output channel-major [ch * nOut + s] (the realign's working
// layout).  False when the window falls outside the recording.
static bool recutWindowCM(FILE* filF, int64_t totalSamples, int64_t startSample, int phase,
                          const neurosuite::core::SpikeWindowSpec& specIn, int16_t* outCM)
{
    neurosuite::core::SpikeWindowSpec spec = specIn;
    if (startSample < 0 || startSample + spec.nSamp > totalSamples) return false;
    const std::int8_t ph = static_cast<std::int8_t>(phase);
    spec.phaseTicks = spec.supersample > 1 ? &ph : nullptr;
    const int nOut = spec.outSamples();
    bool got = false;
    std::int64_t bad = 0;
    neurosuite::core::extractSpikeWindows(
        filF, 1, spec,
        [&](int64_t) { return startSample + spec.peakSample; },
        [&](int64_t, const int16_t* row) {
            for (int s = 0; s < nOut; ++s)
                for (int ch = 0; ch < spec.nChan; ++ch)
                    outCM[static_cast<size_t>(ch) * nOut + s] = row[static_cast<size_t>(s) * spec.nChan + ch];
            got = true;
        }, &bad);
    return got && bad == 0;
}

// ===========================================================================
// KlustersDoc::realignSpikes  (normalised cross-correlation template method)
// ===========================================================================
//
// Algorithm overview
// ------------------
// 1. Load all waveforms for the cluster into a contiguous int16 buffer.
// 2. Compute the cluster template: int16 mean waveform across all spikes.
// 3. Dispatch XcorrDispatch::compute() — runs on CUDA / HIP / SYCL / OMP,
//    returns per-spike optimal lag and normalised xcorr score.
// 4. For each spike with |lag| > 0 and score ≥ minScore:
//      a. Re-extract the waveform at the shifted position (from .dat if
//         available, otherwise by rolling the existing buffer with zero-pad).
//      b. Write the new waveform to .spk.N.
//      c. Update the timestamp in .res.N and the feature row in .fet.N
//         (calling process_refeaturize for re-projection onto PCA basis).
//      d. If the new timestamp violates sort order, perform a sorted
//         insertion into .res / .spk / .clu / .fet and in memory.
//
// The xcorr approach uses the full multi-channel spatiotemporal waveform
// shape rather than the peak of a single channel, so it correctly handles
// spikes detected on different channels within the same cluster.

#include "realign_xcorr.h"   // XcorrDispatch lives here via the dispatch TU
#include "realign_center.h"  // realign_center::circularRecenterShift (shared)
#include "channelmask.h"
#include "pca_refine_dispatch.h"

// Forward declaration — XcorrDispatch is defined in realign_xcorr_dispatch.cpp
namespace XcorrDispatch {
int compute(const int16_t*, const int16_t*,
            int, int, int, int, float, int*, float*);
const char* backendName();
}

// Parse the realign argument string, overriding the caller-supplied defaults.
// Phase-0 decomposition: lifted verbatim out of realignSpikes.  Pure -- it
// touches no member or document state, only the argv-style token list and the
// out-parameters, so it is a free function in this TU (no header change).
// The correlation window (--kernel): none = the whole window, the pre-kernel
// behaviour; gauss / hann = a bell of half-width --kernel-width samples centred
// on the alignment target (peakSampleIndex - 1), so a second spike (a collision)
// in the tail or the lead-in neither feeds the score nor its normalisation;
// template = the template's own channel-summed energy profile, smoothed, floored
// at 2 % -- self-calibrating (the stderiv and super-sampled spaces included),
// no width to choose.  See xcorr_omp_compute_weighted.
using RealignKernel = realign_pass::Kernel;   // the weights: realign_pass::kernelWeights

static void parseRealignArgs(const QString& args,
                             int& maxShift, float& minScore, int& nIter,
                             int& nTopChan, bool& pcaRefine, bool& rmsRecenter,
                             float& rMin, bool& alignCentroid, bool& alignPeak,
                             RealignKernel& kernel, int& kernelWidth)
{
    const QStringList tokens = args.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (qsizetype ti = 0; ti < tokens.size(); ++ti) {
        const QString& tok = tokens[ti];
        if ((tok == QStringLiteral("--threshold") || tok == QStringLiteral("-t"))
                && ti + 1 < tokens.size()) {
            bool ok2; float v = tokens[++ti].toFloat(&ok2);
            if (ok2 && v > 0.0f && v <= 1.0f) minScore = v;
        } else if ((tok == QStringLiteral("--iterations") || tok == QStringLiteral("-i"))
                && ti + 1 < tokens.size()) {
            bool ok2; int v = tokens[++ti].toInt(&ok2);
            if (ok2 && v >= 1 && v <= 20) nIter = v;
        } else if ((tok == QStringLiteral("--maxshift") || tok == QStringLiteral("-m"))
                && ti + 1 < tokens.size()) {
            bool ok2; int v = tokens[++ti].toInt(&ok2);
            if (ok2 && v >= 1) maxShift = v;
        } else if ((tok == QStringLiteral("--topchannels") || tok == QStringLiteral("-k"))
                && ti + 1 < tokens.size()) {
            bool ok2; int v = tokens[++ti].toInt(&ok2);
            if (ok2 && v >= 0) nTopChan = v;
        } else if (tok == QStringLiteral("--pca-refine") ||
                   tok == QStringLiteral("-p")) {
            // patch82 — no value, just a boolean flag.
            pcaRefine = true;
        } else if (tok == QStringLiteral("--recenter-rms")) {
            // RMS circular group-recenter — no value, boolean flag.
            rmsRecenter = true;
        } else if (tok == QStringLiteral("--align-centroid")) {
            // Per-spike reference-free centroid alignment — no value, boolean flag.
            alignCentroid = true;
        } else if (tok == QStringLiteral("--align-peak")) {
            // Per-spike peak on the spike's own top channels (--topchannels), no template.
            alignPeak = true;
        } else if (tok == QStringLiteral("--rmin")
                && ti + 1 < tokens.size()) {
            bool ok2; float v = tokens[++ti].toFloat(&ok2);
            if (ok2 && v >= 0.0f && v <= 1.0f) rMin = v;
        } else if (tok == QStringLiteral("--kernel") && ti + 1 < tokens.size()) {
            const QString v = tokens[++ti].toLower();
            if      (v == QStringLiteral("none"))     kernel = RealignKernel::None;
            else if (v == QStringLiteral("gauss"))    kernel = RealignKernel::Gauss;
            else if (v == QStringLiteral("hann"))     kernel = RealignKernel::Hann;
            else if (v == QStringLiteral("template")) kernel = RealignKernel::Template;
        } else if (tok == QStringLiteral("--kernel-width") && ti + 1 < tokens.size()) {
            bool ok2; int v = tokens[++ti].toInt(&ok2);
            if (ok2 && v >= 1) kernelWidth = v;
        }
    }
}

// The mean waveform of the in-memory buffer (channel-major, spkElems wide): what
// a post-alignment pass builds its correlation window from.
static std::vector<int16_t> realignMeanWaveform(const std::vector<int16_t>& wavBuf,
                                                int64_t N, size_t spkElems)
{
    std::vector<int16_t> mean(spkElems, 0);
    if (N <= 0) return mean;
    std::vector<int64_t> acc(spkElems, 0);
    for (int64_t i = 0; i < N; ++i) {
        const int16_t* w = wavBuf.data()
            + static_cast<ptrdiff_t>(i) * static_cast<ptrdiff_t>(spkElems);
        for (size_t e = 0; e < spkElems; ++e) acc[e] += static_cast<int64_t>(w[e]);
    }
    for (size_t e = 0; e < spkElems; ++e) mean[e] = static_cast<int16_t>(acc[e] / N);
    return mean;
}

static QString realignKernelName(RealignKernel kernel, int kernelWidth)
{
    switch (kernel) {
    case RealignKernel::Gauss:    return QStringLiteral("gauss +-%1").arg(kernelWidth);
    case RealignKernel::Hann:     return QStringLiteral("hann +-%1").arg(kernelWidth);
    case RealignKernel::Template: return QStringLiteral("template energy");
    default:                      return QStringLiteral("none");
    }
}

// Phase-0 decomposition of realignSpikes: optional post-alignment RMS circular
// group-recenter (--recenter-rms).  Lifted verbatim out of realignSpikes; it
// touches no member state -- it transforms the in-memory waveform buffer and
// shift bookkeeping in place and logs through the caller-supplied stream and
// flush -- so it is a free function in this TU (no header change).
//
// Under a correlation window (--kernel) the centroid is that of the WINDOWED
// energy, w[t] * E[t] -- the window weights quadratic forms in the correlation
// (sum w t x, sum w x^2), so it multiplies the energy as it stands.  Without it
// the recenter undid part of what the window bought: the passes kept a second
// spike in the tail out of every lag, and then the group shift was measured on
// the whole window, the tail included.  A bell is followed onto the lobe it
// finds from the target (see circularRecenterShiftWindowed: one pass under a
// window sitting on the target under-corrects); the template-energy window is
// the cluster's own profile and rides with the data, one pass.
static void realignRmsRecenter(std::vector<int16_t>& wavBuf,
                               std::vector<int>& cumShift, int& nShifted,
                               int64_t N, int nChan, int nSamp,
                               size_t spkElems, int peakSamp0, float rMin,
                               RealignKernel kernel, int kernelWidth,
                               QTextStream& log,
                               const std::function<void()>& emitFlush)
{
    // Per-sample energy across the group, summed over all channels.
    std::vector<double> energy(static_cast<size_t>(nSamp), 0.0);
    for (int64_t i = 0; i < N; ++i) {
        const int16_t* w = wavBuf.data()
            + static_cast<ptrdiff_t>(i) * static_cast<ptrdiff_t>(spkElems);
        for (int ch = 0; ch < nChan; ++ch) {
            const int16_t* wc = w + ch * nSamp;
            for (int t = 0; t < nSamp; ++t) {
                const double v = static_cast<double>(wc[t]);
                energy[static_cast<size_t>(t)] += v * v;
            }
        }
    }

    // Circular weighted mean of the energy profile (shared math), under the
    // correlation window when there is one.  `whole` is the unwindowed result:
    // the recenter itself without a window, a line in the log with one.
    const realign_center::RecenterResult whole =
        realign_center::circularRecenterShift(energy.data(), nSamp,
                                              peakSamp0, rMin);
    std::vector<float> kw;
    if (kernel != RealignKernel::None) {
        const std::vector<int16_t> mean = realignMeanWaveform(wavBuf, N, spkElems);
        kw = realign_pass::kernelWeights(kernel, kernelWidth, peakSamp0, nSamp, nChan, mean.data());
    }
    const realign_center::RecenterResult rc = kw.empty() ? whole
        : realign_center::circularRecenterShiftWindowed(
              energy.data(), kw.data(), nSamp, peakSamp0, rMin,
              kernel != RealignKernel::Template);
    if (!kw.empty()) {
        log << "RMS recenter: under the " << realignKernelName(kernel, kernelWidth)
            << " window (whole window: centroid="
            << QString::number(whole.centroid, 'f', 2)
            << " R=" << QString::number(whole.R, 'f', 3)
            << " shift=" << whole.shift << ").\n";
    }

    if (!rc.applied) {
        log << "RMS recenter: R=" << QString::number(rc.R, 'f', 3)
            << " < rmin=" << QString::number(rMin, 'f', 2)
            << " (energy not single-lobed) — recenter skipped.\n";
        emitFlush();
    } else {
        const int dg = rc.shift;
        if (dg != 0) {
            std::vector<int16_t> tmp(spkElems);
            for (int64_t i = 0; i < N; ++i) {
                int16_t* w = wavBuf.data()
                    + static_cast<ptrdiff_t>(i)
                    * static_cast<ptrdiff_t>(spkElems);
                for (int t = 0; t < nSamp; ++t) {
                    const int src = (t + dg + nSamp) % nSamp;
                    for (int ch = 0; ch < nChan; ++ch)
                        tmp[static_cast<size_t>(ch * nSamp + t)] =
                            w[static_cast<size_t>(ch * nSamp + src)];
                }
                std::copy(tmp.begin(), tmp.end(), w);
                cumShift[static_cast<size_t>(i)] += dg;
            }
            // The uniform shift can move previously-unshifted spikes.
            nShifted = 0;
            for (int64_t i = 0; i < N; ++i)
                if (cumShift[static_cast<size_t>(i)] != 0) ++nShifted;
        }

        log << "RMS recenter: centroid="
            << QString::number(rc.centroid, 'f', 2)
            << "  R=" << QString::number(rc.R, 'f', 3)
            << "  group shift=" << dg << " sample(s)";
        if (dg != 0) log << "  (now " << nShifted << " shifted)";
        log << ".\n";
        emitFlush();
    }
}

namespace {
// Nothing here is shared-library surface: loadPca and the PcaBasis type keep
// their contracts untouched.  This is the same code, lifted out of a
// 1800-line function so that the ONE rule it exists to state -- which bases
// can project this group's waveforms -- has a single home.  It had two, and
// they disagreed: the guard demanded an exact channel width while makeFetRow
// tested something else, which is how valid sessions came to be refused.
}   // namespace

KlustersDoc::RealignBasis KlustersDoc::resolveRealignBasis(
        const QString& pcaPath, const QString& pcaDPath, bool isStderivRealign,
        const QString& grpId, int clusterId, int nChan, int nSamp, int nFeatCols,
        QTextStream& log, const std::function<void()>& emitFlush)
{
    RealignBasis out;
    PcaBasis& pca = out.basis;
    const int& nFeatColsRef = nFeatCols;   // named to keep the lines below verbatim
    (void)nFeatColsRef;

    // -----------------------------------------------------------------------

    const QFileInfo _pcaFi(pcaPath);
    const bool      _pcaExists = _pcaFi.exists();
    const qint64    _pcaMtime  = _pcaExists
        ? _pcaFi.lastModified().toMSecsSinceEpoch() : -1;

    if (isStderivRealign && !QFileInfo::exists(pcaDPath))
        log << "WARNING: stderiv PCA basis (.pca.stderiv/.pcaD) for group "
            << grpId << " not found — run ndm_pca_stderiv to generate it.\n";

    if (_pcaExists && realignPcaCache.valid()
        && realignPcaCachePath == pcaPath
        && realignPcaCacheMtime == _pcaMtime) {
        // Cache hit — reuse the basis loaded for an earlier cluster in the batch.
        pca = realignPcaCache;
        log << "PCA file: " << pcaPath << " [cached]\n";
        emitFlush();
    } else {
        log << "PCA file: " << pcaPath
            << (_pcaExists ? " [found]" : " [NOT FOUND]") << "\n";
        emitFlush();
        if (_pcaExists) {
            // PCAE loader (libneurosuite-core): validates magic/version, reads the
            // block-wise body, and populates pca.method/nInputChannels.  core
            // already rejects bad magic / version / short reads and guarantees
            // nCh,data2use,nComp > 0; klusters keeps its upper-bound sanity checks
            // (and the original log lines) against an absurd-but-valid header.  The
            // channel bound is the group's own channel count (nChan) rather than a
            // fixed cap, so high-density probes (Neuropixels-class, nChan > 64) are
            // not spuriously rejected; a valid per-group basis has nCh == nChan
            // (raw) or nChan-1 (stderiv), never more.
            if (!neurosuite::core::loadPca(pcaPath.toStdString(), pca)) {
                pca = PcaBasis{};
            } else if (pca.nCh > nChan || pca.data2use > 4096 || pca.nComp > 64 ||
                       pca.recShift < 0 || pca.recShift + pca.data2use > nSamp) {
                log << "WARNING: .pca header out of range (nCh="
                    << pca.nCh << " nChan=" << nChan
                    << " data2use=" << pca.data2use
                    << " nComp=" << pca.nComp << " recShift="
                    << pca.recShift << ") — ignoring .pca file\n";
                pca = PcaBasis{};
            }
        }
        if (pca.valid()) {
            // Loaded fresh from disk — cache for the rest of the batch so the
            // next cluster reuses it instead of re-reading the basis file.
            realignPcaCache      = pca;
            realignPcaCachePath  = pcaPath;
            realignPcaCacheMtime = _pcaMtime;
        }
    }

    out.nPcaFeats   = pca.valid() ? (pca.nCh * pca.nComp) : 0;
    out.nExtraFeats = (pca.valid() && out.nPcaFeats < nFeatCols)
                            ? (nFeatCols - out.nPcaFeats) : 0;

    // ── Refuse to realign only when features CANNOT be reprojected ───────
    // The commit loop below writes rec.fetRow to the pending .fet AND into
    // the in-memory feature table for every spike, unconditionally.  With no
    // usable basis, makeFetRow returns fixed-size ZERO-FILLED rows (it cannot
    // project without eigenvectors), so the old "WARNING: features will not
    // be recomputed" leaf did something much worse than its words: it shifted
    // .spk/.res and silently zeroed the cluster's features on disk and on
    // screen.  And realigning without reprojection is not well-defined anyway
    // -- the features would keep pointing at the pre-shift positions (the
    // nudge refuses for exactly this reason).
    //
    // WIDTH RULE, corrected: the projectable condition is that the basis is no
    // WIDER than the group, not that it has some exact width.  The earlier
    // version of this guard demanded nCh == nChan-1 for every stderiv feature
    // space and nCh == nChan otherwise -- a local re-derivation of the
    // pipeline's channel-drop rule, and a wrong one.  SDIFF_PASS drops the
    // last channel for orders 1, 3, 4 and 5 but NOT for order 2, and ndm_pca's
    // dropLastChannel (-k) suppresses the drop entirely, so a perfectly good
    // stderiv basis can be nChan wide; a standard basis fitted with a drop can
    // be nChan-1.  Both project fine: wavBuf is allocated at full nChan width
    // and makeFetRow reads channel rows below pca.nCh, which is exactly what
    // the refine path already assumes with chForPca = min(pca.nCh, nChan).
    // Demanding the exact width turned working sessions into hard refusals --
    // the reported break of both manual and automatic realign -- so the guard
    // now refuses only a basis that is missing, empty, or wider than the group
    // (which really cannot be projected), and records a narrower one instead
    // of rejecting it.  The drop is the pipeline's decision, recorded in the
    // artifacts; Klusters reads it off them rather than re-deriving it.
    if (!pca.valid()) {
        log << "ERROR: PCA basis unavailable (" << pcaPath
            << ") — refusing to realign cluster " << clusterId
            << ": features cannot be reprojected, and proceeding would zero"
               " its .fet rows.  Run ndm_pca for this method first.\n";
        emitFlush();
        return out;
    }
    if (pca.nCh <= 0 || pca.nCh > nChan) {
        log << "ERROR: PCA basis is " << pca.nCh << " channels wide but group "
            << grpId << " has only " << nChan
            << " — refusing to realign cluster " << clusterId
            << ": this basis cannot project these waveforms (wrong group's"
               " basis, or a truncated .pca).\n";
        emitFlush();
        return out;
    }
    else if (pca.nCh < nChan)
        log << "PCA: " << pca.nCh << "ch x " << pca.nComp
            << "comp  recShift=" << pca.recShift
            << (pca.centered ? " centered" : "")
            << "  extraFeats=" << out.nExtraFeats
            << "   (basis is " << (nChan - pca.nCh)
            << " channel(s) narrower than the group — the pipeline's channel"
               " drop; remaining .fet columns are carried through verbatim)\n";
    else
        log << "PCA: " << pca.nCh << "ch x " << pca.nComp
            << "comp  recShift=" << pca.recShift
            << (pca.centered ? " centered" : "")
            << "  extraFeats=" << out.nExtraFeats << "\n";
    emitFlush();
    out.usable = true;
    return out;
}

// ---------------------------------------------------------------------------
// The PCA refinement of a realign (--pca-refine, realignMode 1): after the xcorr
// passes, each spike is tried at every lag in [-maxShift, +maxShift] of where it
// now stands and moved to the one where its projection onto the cluster's basis
// has the most energy,
//
//     energy(s) = sum_ch sum_k <basis_ch_k, spike(s) - mean_ch>^2
//
// Each candidate window is cut fresh from the recording (no circular wrap).
// Two functions: the basis the candidates are scored on, and the search.
// ---------------------------------------------------------------------------

// The basis a _D lag space's refinement scores on: its waveform space's (the
// .pca of stderiv_C5 for stderiv_C5_D34).  The lag basis holds PC1 at three lags
// on a widened window, so its projection energy has no single peak at the
// alignment; the waveform space's basis is the one the same refinement uses when
// that space is shown, over the same .spk.  Invalid, with the reason in the log,
// when that basis is not there or is not this .spk's (the refinement is skipped).
static neurosuite::core::PcaBasis realignLagRefineBasis(const QString& waveformPcaPath,
                                                        const neurosuite::core::PcaBasis& lagBasis,
                                                        int nChan, int nSamp, QTextStream& log)
{
    neurosuite::core::PcaBasis b;
    const QString name = QFileInfo(waveformPcaPath).fileName();
    if (!neurosuite::core::loadPca(waveformPcaPath.toStdString(), b) || !b.valid()) {
        log << "PCA-projection refine: a lag space refines on its waveform space's basis, and " << name
            << " is not there — skipped; the xcorr alignment stands.\n";
        return neurosuite::core::PcaBasis{};
    }
    if (b.nCh > nChan || b.recShift < 0 || b.recShift + b.data2use > nSamp
        || neurosuite::core::hasTemporalDiff(b.method) != neurosuite::core::hasTemporalDiff(lagBasis.method)) {
        log << "PCA-projection refine: " << name << " does not fit these waveforms (" << b.nCh << " channels, window "
            << b.recShift << "+" << b.data2use << " of " << nSamp << ") — skipped; the xcorr alignment stands.\n";
        return neurosuite::core::PcaBasis{};
    }
    log << "PCA-projection refine: on the waveform space's basis, " << name << " (a lag space).\n";
    return b;
}

// The basis the refinement scores on: a COPY of the space's basis, restricted to
// the curator's channel selection and weighted by the correlation window.
static neurosuite::core::PcaBasis realignRefineBasis(const neurosuite::core::PcaBasis& pca,
                                                     const QList<int>& channelSelection,
                                                     RealignKernel kernel, int kernelWidth,
                                                     int peakSamp0, int nSamp, int nChan,
                                                     const std::vector<int16_t>& wavBuf, int64_t N,
                                                     QTextStream& log)
{
    using PcaBasis = neurosuite::core::PcaBasis;
    const size_t spkElems = static_cast<size_t>(nChan) * static_cast<size_t>(nSamp);
    // ── Channel restriction ───────────────────────────────────────────────
    // Ctrl+click on the waveform view picks channels; the matrix views already
    // honour that selection and the alignment did not.  The refine pass scores
    // each candidate shift by PCA-projection energy summed over channels, so a
    // channel the curator has excluded was still voting on where every spike
    // lands.
    //
    // The restriction is applied to a COPY OF THE BASIS, by zeroing the
    // eigenvector rows of the dropped channels, rather than by teaching the
    // scoring code about a mask.  Two reasons, both load-bearing:
    //
    //  1. The energy is Σ_ch Σ_k (Σ_u ev[k·d2u+u]·(x−μ))².  A zeroed ev row
    //     makes that channel's score identically zero, so it contributes
    //     nothing.  The CPU loop reads pca.evec and the CUDA kernel is handed
    //     evecFlat packed from the same pca.evec, so BOTH honour the mask with
    //     no kernel change and no dispatch-signature change.  Put the mask in
    //     the code instead and the CPU and GPU become two implementations of
    //     one rule -- which is exactly how this codebase ended up with two
    //     single-linkage routines that differed by an order of complexity.
    //
    //  2. It must NOT touch `pca` itself.  That object is cached into
    //     realignPcaCache for the rest of the batch (a masked cache would
    //     silently follow a stale selection into the next cluster), and it is
    //     ALSO the basis the feature recomputation projects through -- zeroing
    //     it there would write zeroed features for the dropped channels into
    //     the .fet.  The mask belongs to the refine pass and nowhere else.
    PcaBasis pcaRef = pca;
    {
        std::vector<int> sel;
        sel.reserve(channelSelection.size());
        for (int c : channelSelection) sel.push_back(c);
        // Mask against the BASIS channel count, not the group's: a stderiv
        // basis is built on nChan-1 channels (the trailing one is linearly
        // dependent and dropped), so pca.nCh is the only count that indexes
        // pca.evec safely.
        const std::vector<int> keep = cmResolveMask(sel, pcaRef.nCh);
        if (!keep.empty()) {
            for (int ch = 0; ch < pcaRef.nCh; ++ch) {
                if (std::find(keep.begin(), keep.end(), ch) != keep.end()) continue;
                std::fill(pcaRef.evec[static_cast<size_t>(ch)].begin(),
                          pcaRef.evec[static_cast<size_t>(ch)].end(), 0.0);
            }
            log << "PCA-projection refine restricted to " << keep.size()
                << " of " << pcaRef.nCh << " basis channels (selection:";
            for (int c : keep) log << " " << c;
            log << ")\n";
            if (pca.nCh != nChan)
                log << "  NOTE: this basis is stderiv-derived (" << pca.nCh
                    << " basis channels for " << nChan << " raw), so a basis "
                    << "channel is a spatial derivative, not raw channel n.\n";
        }
    }

    // ── Correlation window ────────────────────────────────────────────────
    // Under --kernel the xcorr passes score sum_t w[t] T[t] x[t+lag]; the
    // refine scored sum_u ev[u] (x[u] - mu[u]) over the basis' whole window,
    // so a second spike the passes had been told to ignore voted again on
    // where each spike lands.  The windowed projection is the same inner
    // product under the same weight, sum_u w[u] ev[u] (x[u] - mu[u]), and it
    // goes where the channel restriction goes and for the same reasons: into
    // the COPY of the basis, ev'[k][u] = ev[k][u] * w[recShift + u].  The CPU
    // loop and the GPU kernel both read pcaRef.evec, so both honour it; the
    // means are untouched (w multiplies the centred sample), and `pca`, the
    // basis the features are recomputed through, never sees the window.
    // Candidates are cut with their target on peakSamp0, which is where the
    // window sits.  NOT normalised by the windowed spike energy, unlike the
    // correlation: the refine maximises an energy, so a larger second spike
    // slid onto the window's centre still scores high -- the window narrows
    // what votes, it does not make the refine a collision guard.
    if (kernel != RealignKernel::None) {
        const std::vector<int16_t> mean = realignMeanWaveform(wavBuf, N, spkElems);
        const std::vector<float> kw = realign_pass::kernelWeights(kernel, kernelWidth, peakSamp0,
                                                           nSamp, nChan, mean.data());
        if (!kw.empty()) {
            for (int ch = 0; ch < pcaRef.nCh; ++ch) {
                std::vector<double>& ev = pcaRef.evec[static_cast<size_t>(ch)];
                for (int k = 0; k < pcaRef.nComp; ++k)
                    for (int u = 0; u < pcaRef.data2use; ++u) {
                        const int s = pcaRef.recShift + u;
                        const double w = (s >= 0 && s < nSamp)
                            ? static_cast<double>(kw[static_cast<size_t>(s)]) : 0.0;
                        ev[static_cast<size_t>(k) * static_cast<size_t>(pcaRef.data2use)
                           + static_cast<size_t>(u)] *= w;
                    }
            }
            log << "PCA-projection refine under the "
                << realignKernelName(kernel, kernelWidth) << " window.\n";
        }
    }
    return pcaRef;
}

// What the search reads and may not change.
struct RealignRefineInput {
    QString  rawPath;                    // the recording the candidates are cut from
    int64_t  totalSamples = 0;           // its length
    int      totalNbChan  = 0;           // its channels
    QList<int> groupChannels;            // the group's channels in it
    int      nChan = 0, nSamp = 0, peakSamp0 = 0, maxShift = 0;
    const neurosuite::core::PcaBasis* pca = nullptr;       // the space's basis (sizes, means)
    const neurosuite::core::PcaBasis* pcaRef = nullptr;    // realignRefineBasis: what is scored on
    // The stderiv space: candidates are transformed as the .spk was built.
    bool     stderiv = false, stderivSeeded = true;
    neurosuite::core::SdiffOrder stderivOrder = neurosuite::core::SdiffOrder::AllPairs;
    const int* stderivPartner = nullptr;
    const int* stderivSetOff  = nullptr;
    const int* stderivSetMem  = nullptr;
    const neurosuite::core::ChannelExprSet* stderivExpr = nullptr;
    const std::vector<int64_t>* clusterTs = nullptr;        // the spikes' times before the realign
    const std::vector<char>*    measuredCorrected = nullptr; // not refined: collision rows, rows with an extended record
    std::function<void()> computeStarts;                     // timing mark, may be empty
};

// The search.  For every spike that moves: cumShift gets the lag added and its
// row of wavBuf becomes the window cut at the new time (so that the statistics
// see it as it will be written).  filFp82 is the open recording; the parallel
// CPU path opens its own handles.  GPU when one is there and the cluster is large
// enough (not in a stderiv space), else the CPU loop.
static void realignPcaRefineSearch(FILE* filFp82, const RealignRefineInput& in,
                                   std::vector<int>& cumShift, std::vector<int16_t>& wavBuf,
                                   int& nRefined, int& nClamped,
                                   QTextStream& log, const std::function<void()>& emitFlush)
{
    const int      nChan = in.nChan, nSamp = in.nSamp, peakSamp0 = in.peakSamp0, maxShift = in.maxShift;
    const size_t   spkElems = static_cast<size_t>(nChan) * static_cast<size_t>(nSamp);
    const int64_t  N = static_cast<int64_t>(cumShift.size());
    const int      totalNbChanP82 = in.totalNbChan;
    const QList<int>& groupChannelsP82 = in.groupChannels;
    const QString& filPathP82 = in.rawPath;
    const int64_t  totalSamplesP82 = in.totalSamples;
    const neurosuite::core::PcaBasis& pca = *in.pca;
    const neurosuite::core::PcaBasis& pcaRef = *in.pcaRef;
    const bool     isStderivRealign = in.stderiv, stderivSeeded = in.stderivSeeded;
    const neurosuite::core::SdiffOrder stderivOrder = in.stderivOrder;
    const int* stderivPartnerPtr = in.stderivPartner;
    const int* stderivSetOffPtr  = in.stderivSetOff;
    const int* stderivSetMemPtr  = in.stderivSetMem;
    const neurosuite::core::ChannelExprSet* stderivExprPtr = in.stderivExpr;
    const std::vector<int64_t>& clusterTs = *in.clusterTs;
    const std::vector<char>&    measuredCorrected = *in.measuredCorrected;
    nRefined = 0;
    nClamped = 0;       // spikes whose every candidate window ran off the recording

    std::vector<int16_t> rawFrame(
        static_cast<size_t>(nSamp * totalNbChanP82));
    std::vector<int16_t> candCM(static_cast<size_t>(spkElems));

    // Use the SMALLER of pca.nCh and nChan in case they disagree
    // (stderiv pipelines drop one channel; pca.nCh = nChan - 1).
    const int chForPca = std::min(pca.nCh, nChan);
    const int kComp    = pca.nComp;
    const int d2u      = pca.data2use;
    const int rShift   = pca.recShift;
    const bool centered = pca.centered;
    const bool useStder = isStderivRealign;


    // ── GPU PCA-refine fast path ─────────────────────────────────
    // For large clusters this replaces the per-spike per-candidate
    // CPU loop below with: one wide .fil read per spike (covers all
    // candidates) + one GPU kernel that evaluates every (spike,
    // candidate) PCA energy and returns the argmax shift per spike.
    //
    // Returns true when the GPU path completed; otherwise we fall
    // through to the CPU loop unchanged.
    if (in.computeStarts) in.computeStarts();
    bool gpuPathRan = false;
    do {
        if (!PcaRefineGpu::hasGpu()) break;
        if (N < PcaRefineGpu::gpuThreshold()) break;
        // The GPU kernel's stderiv is fixed: the all-pairs spatial
        // derivative seeded with zero.  The CPU loop below applies the
        // .spk's own transform (stderivOrder: _C<n>, _S<n>, an
        // sdiffPairs pattern or expression, seeded from the previous
        // sample), so for a stderiv feature space the two would score
        // different waveforms and pick different shifts.  Only the raw
        // space, where both project the same samples, takes the GPU.
        if (useStder) break;
        if (nChan > 256) break;        // safety — kernel sums across nChan in one block
        const int M       = 2 * maxShift + 1;
        // Each candidate c in [0,M) feeds the kernel rShift+d2u raw
        // samples at channel-row offset [c, c+rShift+d2u); the widest
        // candidate (c = 2*maxShift) therefore needs
        // 2*maxShift + rShift + d2u samples per channel row.  The old
        // nSamp+2*maxShift only covers that when nSamp >= rShift+d2u.
        // When the stderiv pre-roll plus the PCA window exceed nSamp
        // (e.g. d2u == nSamp with rShift >= 1) the top candidates read
        // past their channel row — into the next channel for interior
        // spikes, and past the d_raw allocation for the last spike,
        // which raises an illegal memory access that poisons the CUDA
        // context for the rest of the session (every later GPU call,
        // including the grouping-assistant malloc, then fails sticky).
        // Size the buffer for the widest read so the absolute samples
        // each candidate uses are unchanged but never truncated.
        const int wideLen = 2 * maxShift + std::max(nSamp, rShift + d2u);

        // Bound the working buffer at ~512 MB to avoid surprising
        // the GPU on very large clusters.  Above this the CPU loop
        // is still fast enough that splitting the batch isn't
        // worth the code.
        const long long rawBytes =
            static_cast<long long>(N) * nChan * wideLen * sizeof(int16_t);
        if (rawBytes > static_cast<long long>(512) * 1024 * 1024) break;

        std::vector<int16_t> rawWindows(
            static_cast<size_t>(N) * nChan * wideLen, 0);
        std::vector<int> validRow(static_cast<size_t>(N), 1);

        // ── Phase A — read one wide window per spike ────────────
        // Saves ~M× the .fil syscalls vs the CPU per-candidate loop.
        // A spike whose widest candidate runs off the .fil edge
        // gets validRow[i]=0 — those drop into the CPU path so
        // edge-clamp accounting (nClamped) matches the legacy
        // behaviour exactly.
        int prepared = 0;
        for (int64_t i = 0; i < N; ++i) {
            const int   curr = cumShift[static_cast<size_t>(i)];
            const int64_t baseTs = clusterTs[static_cast<size_t>(i)] + curr;
            const int64_t leftStart = baseTs - maxShift
                                    - static_cast<int64_t>(peakSamp0);
            if (leftStart < 0 ||
                leftStart + wideLen > totalSamplesP82) {
                validRow[static_cast<size_t>(i)] = 0;
                continue;
            }
            const std::int64_t rawOff = static_cast<std::int64_t>(leftStart)
                               * static_cast<std::int64_t>(totalNbChanP82)
                               * static_cast<std::int64_t>(sizeof(short));
            if (neurosuite::core::fseek64(filFp82, rawOff, SEEK_SET) != 0) {
                validRow[static_cast<size_t>(i)] = 0;
                continue;
            }
            // Read sample-major into rawFrame (reused), then
            // gather to channel-major into rawWindows.
            std::vector<int16_t> wide(
                static_cast<size_t>(wideLen) * totalNbChanP82);
            if (fread(wide.data(), sizeof(short),
                      wide.size(), filFp82) != wide.size()) {
                validRow[static_cast<size_t>(i)] = 0;
                continue;
            }
            int16_t* spkBase = rawWindows.data()
                             + static_cast<size_t>(i) * nChan * wideLen;
            for (int t = 0; t < wideLen; ++t)
                for (int ci = 0; ci < nChan; ++ci)
                    spkBase[static_cast<size_t>(ci) * wideLen + t] =
                        wide[static_cast<size_t>(t) * totalNbChanP82
                           + groupChannelsP82[ci]];
            ++prepared;
        }

        if (prepared < PcaRefineGpu::gpuThreshold()) break;

        // ── Phase B — pack PCA basis into flat float arrays ─────
        std::vector<float> evecFlat(
            static_cast<size_t>(chForPca) * kComp * d2u);
        std::vector<float> meansFlat(
            centered ? static_cast<size_t>(chForPca) * d2u : 0);
        for (int ch = 0; ch < chForPca; ++ch) {
            const auto& ev = pcaRef.evec[static_cast<size_t>(ch)];
            for (int k = 0; k < kComp; ++k)
                for (int u = 0; u < d2u; ++u)
                    evecFlat[static_cast<size_t>(ch) * kComp * d2u
                           + static_cast<size_t>(k) * d2u + u] =
                        static_cast<float>(ev[static_cast<size_t>(k) * d2u + u]);
            if (centered) {
                const auto& mu = pca.means[static_cast<size_t>(ch)];
                for (int u = 0; u < d2u; ++u)
                    meansFlat[static_cast<size_t>(ch) * d2u + u] =
                        static_cast<float>(mu[static_cast<size_t>(u)]);
            }
        }

        // ── Phase C — kernel launch + best-shift collection ─────
        std::vector<int> bestShiftGpu(static_cast<size_t>(N), 0);
        const int rc = PcaRefineGpu::refine(
            static_cast<int>(N), M, wideLen, nSamp, nChan, chForPca,
            kComp, d2u, rShift, maxShift,
            centered ? 1 : 0, useStder ? 1 : 0,
            rawWindows.data(),
            evecFlat.data(),
            centered ? meansFlat.data() : nullptr,
            bestShiftGpu.data());
        if (rc != 0) {
            log << "  PCA-refine GPU dispatch returned "
                << rc << " — falling back to CPU.\n";
            emitFlush();
            break;
        }

        // ── Phase D — apply shifts + refresh wavBuf per spike ────
        // For spikes where validRow[i] == 0 (edge-clamped), we
        // mark them as clamped and leave cumShift untouched —
        // matches the CPU path's "every candidate ran off the
        // .fil edge" accounting.
        std::vector<int16_t> gpuFrame(
            static_cast<size_t>(nSamp) * totalNbChanP82);
        for (int64_t i = 0; i < N; ++i) {
            if (!validRow[static_cast<size_t>(i)]) { ++nClamped; continue; }
            // The candidates are raw cuts: a collision row keeps the lag its
            // corrected record gave.
            if (measuredCorrected[static_cast<size_t>(i)]) continue;
            const int bestS = bestShiftGpu[static_cast<size_t>(i)];
            if (bestS == 0) continue;

            cumShift[static_cast<size_t>(i)] = cumShift[static_cast<size_t>(i)] + bestS;
            ++nRefined;

            // Refresh wavBuf[i] from .fil at the chosen position
            // (same logic as the CPU branch below).
            const int64_t bestStart =
                clusterTs[static_cast<size_t>(i)] + cumShift[static_cast<size_t>(i)]
              - static_cast<int64_t>(peakSamp0);
            const std::int64_t bestOff = static_cast<std::int64_t>(bestStart)
                                * static_cast<std::int64_t>(totalNbChanP82)
                                * static_cast<std::int64_t>(sizeof(short));
            if (neurosuite::core::fseek64(filFp82, bestOff, SEEK_SET) != 0) continue;
            if (fread(gpuFrame.data(), sizeof(short),
                      gpuFrame.size(), filFp82)
                    != gpuFrame.size()) continue;
            int16_t* wTgt = wavBuf.data()
                + static_cast<ptrdiff_t>(i) * static_cast<ptrdiff_t>(spkElems);
            for (int t = 0; t < nSamp; ++t)
                for (int ci = 0; ci < nChan; ++ci)
                    wTgt[static_cast<size_t>(ci) * nSamp + t] =
                        gpuFrame[static_cast<size_t>(t) * totalNbChanP82
                               + groupChannelsP82[ci]];
            if (useStder) {
                std::vector<int16_t> seedBuf;
                const int16_t* seed = !stderivSeeded ? nullptr : readStderivSeed(filFp82, bestOff, totalNbChanP82, groupChannelsP82,
                    stderivOrder, stderivPartnerPtr, stderivSetOffPtr, stderivSetMemPtr, seedBuf, stderivExprPtr);
                neurosuite::core::applyStderivTransform(stderivOrder, wTgt, nChan, nSamp, wTgt, stderivPartnerPtr,
                    seed, stderivSetOffPtr, stderivSetMemPtr, stderivExprPtr);
            }
        }
        gpuPathRan = true;
    } while (false);

    // ── CPU per-spike refine (GPU path not taken) ────────────────────
    // Each spike's best-shift search is independent: it reads from
    // .fil and writes only its own cumShift[i] and wavBuf[i] slot.  The
    // only shared mutable state is the .fil handle (its file position)
    // and the rawFrame/candCM scratch buffers, so we parallelise across
    // spikes — each thread gets its own handle + buffers.  Falls back to
    // a serial loop when OpenMP is unavailable or per-thread handles
    // cannot be opened, giving identical results either way.
    if (!gpuPathRan) {
        enum class RefineResult { None, Refined, Clamped };
        auto refineSpike =
            [&](int64_t i, FILE* spikeFp,
                std::vector<int16_t>& frameBuf,
                std::vector<int16_t>& candBuf) -> RefineResult {
        // The candidates are raw cuts: a collision row keeps the lag its
        // corrected record gave.
        if (measuredCorrected[static_cast<size_t>(i)]) return RefineResult::None;
        const int   curr = cumShift[static_cast<size_t>(i)];
        const int64_t baseTs = clusterTs[static_cast<size_t>(i)] + curr;
        int bestS = 0;
        double bestEnergy = -1.0;
        int validCandidates = 0;
        for (int s = -maxShift; s <= maxShift; ++s) {
            const int64_t candStart = baseTs + s
                                    - static_cast<int64_t>(peakSamp0);
            if (candStart < 0 ||
                candStart + nSamp > totalSamplesP82) continue;

            const std::int64_t rawOff = static_cast<std::int64_t>(candStart)
                               * static_cast<std::int64_t>(totalNbChanP82)
                               * static_cast<std::int64_t>(sizeof(short));
            if (neurosuite::core::fseek64(spikeFp, rawOff, SEEK_SET) != 0) continue;
            if (fread(frameBuf.data(), sizeof(short),
                      frameBuf.size(), spikeFp)
                    != frameBuf.size()) continue;

            // Subset to group channels (sample-major in rawFrame
            // → channel-major for PCA projection).
            for (int t = 0; t < nSamp; ++t)
                for (int ci = 0; ci < nChan; ++ci)
                    candBuf[static_cast<size_t>(ci * nSamp + t)] =
                        frameBuf[static_cast<size_t>(
                            t * totalNbChanP82 + groupChannelsP82[ci])];

            // Apply stderiv transform in-place if pipeline needs it.
            // Spatial order from the basis; matches the disk-write block.
            if (useStder) {
                std::vector<int16_t> seedBuf;
                const int16_t* seed = !stderivSeeded ? nullptr : readStderivSeed(spikeFp, rawOff, totalNbChanP82, groupChannelsP82,
                    stderivOrder, stderivPartnerPtr, stderivSetOffPtr, stderivSetMemPtr, seedBuf, stderivExprPtr);
                neurosuite::core::applyStderivTransform(stderivOrder, candBuf.data(), nChan, nSamp, candBuf.data(), stderivPartnerPtr,
                    seed, stderivSetOffPtr, stderivSetMemPtr, stderivExprPtr);
            }

            // PCA projection energy — shared primitive in
            // libneurosuite-core (same math the GPU kernel mirrors and
            // the plugin's Stage 2 uses).  candCM is channel-major
            // [ch*nSamp+t]; core derives chForPca/kComp/d2u/rShift/
            // centered from pca.  The core fn additionally bounds-guards
            // sIdx, a no-op here because the loader rejects any basis with
            // recShift + data2use > nSamp.
            const double energy = neurosuite::core::pcaProjectionEnergy(
                candBuf.data(), nChan, nSamp, pcaRef);
            ++validCandidates;

            if (energy > bestEnergy) {
                bestEnergy = energy;
                bestS = s;
            }
        }

        if (validCandidates == 0) {
            // Every candidate ran off the .fil edge — nothing we
            // can do, leave cumShift unchanged.
            return RefineResult::Clamped;
        }
        if (bestS == 0) return RefineResult::None;   // already optimal

        cumShift[static_cast<size_t>(i)] = curr + bestS;

        // Refresh wavBuf[i] from the .fil at the chosen position
        // so the downstream score-stats block uses post-refine
        // content.  We need to re-extract once more (we don't
        // cache the per-candidate candCM, only the winning bestS).
        {
            const int64_t bestStart =
                clusterTs[static_cast<size_t>(i)]
              + cumShift[static_cast<size_t>(i)]
              - static_cast<int64_t>(peakSamp0);
            const std::int64_t bestOff = static_cast<std::int64_t>(bestStart)
                                * static_cast<std::int64_t>(totalNbChanP82)
                                * static_cast<std::int64_t>(sizeof(short));
            if (neurosuite::core::fseek64(spikeFp, bestOff, SEEK_SET) == 0 &&
                fread(frameBuf.data(), sizeof(short),
                      frameBuf.size(), spikeFp) == frameBuf.size()) {
                int16_t* wTgt = wavBuf.data()
                    + static_cast<ptrdiff_t>(i)
                    * static_cast<ptrdiff_t>(spkElems);
                for (int t = 0; t < nSamp; ++t)
                    for (int ci = 0; ci < nChan; ++ci)
                        wTgt[static_cast<size_t>(ci * nSamp + t)] =
                            frameBuf[static_cast<size_t>(
                                t * totalNbChanP82
                              + groupChannelsP82[ci])];
                if (useStder) {
                    std::vector<int16_t> seedBuf;
                    const int16_t* seed = !stderivSeeded ? nullptr : readStderivSeed(spikeFp, bestOff, totalNbChanP82, groupChannelsP82,
                        stderivOrder, stderivPartnerPtr, stderivSetOffPtr, stderivSetMemPtr, seedBuf, stderivExprPtr);
                    neurosuite::core::applyStderivTransform(stderivOrder, wTgt, nChan, nSamp, wTgt, stderivPartnerPtr,
                        seed, stderivSetOffPtr, stderivSetMemPtr, stderivExprPtr);
                }
            }
        }
        return RefineResult::Refined;
        };  // refineSpike

        // Dispatch: parallel across spikes when OpenMP is available and
        // the cluster is large enough to amortise thread setup; each
        // thread opens its own .fil handle and owns its scratch buffers.
        bool ranParallel = false;
#ifdef _OPENMP
        const int nThr = omp_get_max_threads();
        if (nThr > 1 && N >= 64) {
            std::vector<FILE*> fh(static_cast<size_t>(nThr), nullptr);
            bool allOpen = true;
            for (int t = 0; t < nThr; ++t) {
                fh[static_cast<size_t>(t)] =
                    fopen(filPathP82.toLocal8Bit().constData(), "rb");
                if (!fh[static_cast<size_t>(t)]) { allOpen = false; break; }
            }
            if (allOpen) {
                // nRefined and nClamped are reference parameters, and a reduction variable may not
                // have reference type (MSVC C3030; GCC and Clang accept it): reduce on locals.
                int refinedHere = 0, clampedHere = 0;
                #pragma omp parallel reduction(+:refinedHere, clampedHere)
                {
                    const int tid = omp_get_thread_num();
                    FILE* filT = fh[static_cast<size_t>(tid)];
                    std::vector<int16_t> rawT(rawFrame.size());
                    std::vector<int16_t> candT(candCM.size());
                    #pragma omp for schedule(dynamic, 16)
                    for (int64_t i = 0; i < N; ++i) {
                        const RefineResult r =
                            refineSpike(i, filT, rawT, candT);
                        if (r == RefineResult::Refined)      ++refinedHere;
                        else if (r == RefineResult::Clamped) ++clampedHere;
                    }
                }
                nRefined += refinedHere;
                nClamped += clampedHere;
                ranParallel = true;
            }
            for (FILE* h : fh) if (h) fclose(h);
        }
#endif
        if (!ranParallel) {
            for (int64_t i = 0; i < N; ++i) {
                const RefineResult r =
                    refineSpike(i, filFp82, rawFrame, candCM);
                if (r == RefineResult::Refined)      ++nRefined;
                else if (r == RefineResult::Clamped) ++nClamped;
            }
        }
    }  // if (!gpuPathRan)
}

// ---------------------------------------------------------------------------
// The application of a realign: the rows go to the space's three working files,
// to the in-memory tables of the parent and the child layer, and into the batch
// of waveform records the caller hands to the overlay.  @p forward writes each
// row as realigned; otherwise as it was before (the same writes with the kept
// values).  Everything a realign does before this call only reads.
// ---------------------------------------------------------------------------
static void realignApplyRows(const std::vector<KlustersDoc::PendingSpkRecord>& rows, bool forward,
                             int64_t bytesPerSpike, int timeDim, int nFeatCols,
                             FILE* spkW, FILE* resW, FILE* fetW,
                             Data* clusteringData, Data* childData,
                             QHash<qint64, std::shared_ptr<const QByteArray>>& overlayBatch)
{
    std::vector<int64_t> oldRow(static_cast<size_t>(timeDim), 0);
    for (const KlustersDoc::PendingSpkRecord& rec : rows) {
        const int64_t dest = rec.destPos;
        const int64_t ts   = forward ? rec.ts : rec.origTs;
        const std::shared_ptr<const QByteArray>& spk = forward ? rec.spk : rec.origSpk;
        if (!forward) {
            for (int col = 0; col < nFeatCols; ++col)
                oldRow[static_cast<size_t>(col)] = static_cast<int64_t>(rec.origFet.at(col));
            oldRow[static_cast<size_t>(nFeatCols)] = rec.origTs;
        }
        const std::vector<int64_t>& fetRow = forward ? rec.fetRow : oldRow;

        neurosuite::core::fseek64(spkW, static_cast<std::int64_t>(dest) * static_cast<std::int64_t>(bytesPerSpike), SEEK_SET);
        fwrite(spk->constData(), 1, static_cast<size_t>(spk->size()), spkW);

        // The .res follows the .spk window: .spk[i] is the recording at .res[i].
        neurosuite::core::fseek64(resW, static_cast<std::int64_t>(dest) * static_cast<std::int64_t>(sizeof(int64_t)), SEEK_SET);
        fwrite(&ts, sizeof(int64_t), 1, resW);

        const std::int64_t fetOff = static_cast<std::int64_t>(sizeof(int32_t))
            + static_cast<std::int64_t>(dest) * static_cast<std::int64_t>(timeDim)
              * static_cast<std::int64_t>(sizeof(int64_t));
        neurosuite::core::fseek64(fetW, fetOff, SEEK_SET);
        fwrite(fetRow.data(), sizeof(int64_t), static_cast<size_t>(timeDim), fetW);

        // The in-memory tables, so that the views show the rows without a save.  The
        // child layer is a second Data over the same spikes and gets the same rows.
        QList<dataType> vals;
        vals.reserve(nFeatCols);
        for (int col = 0; col < nFeatCols; ++col)
            vals.append(static_cast<dataType>(fetRow[static_cast<size_t>(col)]));
        clusteringData->updateFeatureRow(static_cast<dataType>(dest + 1), vals);
        clusteringData->updateTimestamp(static_cast<dataType>(dest + 1), static_cast<dataType>(ts));
        if (childData) {
            childData->updateFeatureRow(static_cast<dataType>(dest + 1), vals);
            childData->updateTimestamp(static_cast<dataType>(dest + 1), static_cast<dataType>(ts));
        }

        overlayBatch.insert(static_cast<qint64>(dest) * static_cast<qint64>(bytesPerSpike), spk);
    }
}

// ---------------------------------------------------------------------------
// The last stages of a realign before anything is written: where each spike
// goes (realignNewTimes), whether the stored rows are what the recording holds
// at their times (realignVerifyStoredRows), and the new row of each spike
// (realignPlanRows).  They share how a window is cut (RealignCut).
// ---------------------------------------------------------------------------

// How a window of the shown space is cut from the recording.
struct RealignCut {
    FILE*    fil = nullptr;              // the recording, open
    QString  path;
    int64_t  totalSamples = 0;
    int      totalNbChan  = 0;
    QList<int> groupChannels;            // the group's channels in it
    int      nChan = 0, nSamp = 0;       // of the space (a super-sampled space: ticks)
    int      peakSamp0 = 0;              // 0-based, of the space
    int      basePeak0 = 0;              // 0-based, at the recording's rate
    int      upFactor  = 1;
    neurosuite::core::SpikeWindowSpec upCut;                // the super-sampled cut (recutWindowCM)
    bool     spkIsTransformed = false;   // the .spk holds stderiv waveforms
    bool     stderivSeeded = true;
    neurosuite::core::SdiffOrder stderivOrder = neurosuite::core::SdiffOrder::AllPairs;
    const int* stderivPartner = nullptr;
    const int* stderivSetOff  = nullptr;
    const int* stderivSetMem  = nullptr;
    const neurosuite::core::ChannelExprSet* stderivExpr = nullptr;
    // The rows the recording does not hold (a residual spike's: a window less
    // another unit's spike) and their extended records (formats/spkx.md): such a
    // row is cut from there, never from the recording.  Null: no such rows.
    // (Base rate only: a super-sampled space's rows are not cut from it.)
    const neurofileio::SpkxFile* ext = nullptr;
    // Why the stage's rows of residual spikes may have no extended record (a .spkx set
    // aside by a dedup, one of other rows, none in a stage with rows of its own): the
    // check's failure then says to rebuild it.  Empty: nothing to say.
    QString extendedHint;
};

// The group's window starting at `startSample`, read from the raw file and
// put in the .spk's space (channel-major, stderiv transform when the .spk
// has one), as the verification below and its diagnosis compare it.
// With `allPairs`, the transform is all-pairs and unseeded instead: what
// KiloKlustaKwik's checkpoint and Phase-2b re-cuts write (ApplySdiffAllpairs-
// TemporalDiff), whatever the group's pattern.
// A super-sampled .spk: the window is the recording's nSamp raw samples
// interpolated to factor ticks at the spike's phase (recutWindowCM with the
// kernel spec above), not nSamp raw frames.
static bool realignCutStored(const RealignCut& c, int64_t startSample, std::vector<int16_t>& out,
                             bool allPairs = false, int phase = 0)
{
    FILE* const filF = c.fil;
    const int64_t totalSamples = c.totalSamples;
    const int totalNbChan = c.totalNbChan, nChan = c.nChan, nSamp = c.nSamp, upFactor = c.upFactor;
    const QList<int>& groupChannels = c.groupChannels;
    const neurosuite::core::SpikeWindowSpec& upCut = c.upCut;
    const bool spkIsTransformed = c.spkIsTransformed, stderivSeeded = c.stderivSeeded;
    const neurosuite::core::SdiffOrder stderivOrder = c.stderivOrder;
    const int* stderivPartnerPtr = c.stderivPartner;
    const int* stderivSetOffPtr  = c.stderivSetOff;
    const int* stderivSetMemPtr  = c.stderivSetMem;
    const neurosuite::core::ChannelExprSet* stderivExprPtr = c.stderivExpr;
    if (upFactor > 1) {
        out.assign(static_cast<size_t>(nChan * nSamp), 0);
        return recutWindowCM(filF, totalSamples, startSample, phase, upCut, out.data());
    }
    if (startSample < 0 || startSample + nSamp > totalSamples) return false;
    const std::int64_t off = static_cast<std::int64_t>(startSample)
                           * static_cast<std::int64_t>(totalNbChan)
                           * static_cast<std::int64_t>(sizeof(short));
    std::vector<int16_t> frame(static_cast<size_t>(nSamp * totalNbChan));
    if (neurosuite::core::fseek64(filF, off, SEEK_SET) != 0
        || fread(frame.data(), sizeof(short), frame.size(), filF) != frame.size())
        return false;
    out.assign(static_cast<size_t>(nChan * nSamp), 0);
    for (int sm = 0; sm < nSamp; ++sm)
        for (int ci = 0; ci < nChan; ++ci)
            out[static_cast<size_t>(ci * nSamp + sm)] =
                frame[static_cast<size_t>(sm * totalNbChan + groupChannels[ci])];
    if (spkIsTransformed && allPairs) {
        neurosuite::core::applyStderivTransform(neurosuite::core::SdiffOrder::AllPairs,
            out.data(), nChan, nSamp, out.data());
    } else if (spkIsTransformed) {
        std::vector<int16_t> seedBuf;
        const int16_t* seed = !stderivSeeded ? nullptr : readStderivSeed(filF, off, totalNbChan, groupChannels,
            stderivOrder, stderivPartnerPtr, stderivSetOffPtr, stderivSetMemPtr, seedBuf, stderivExprPtr);
        neurosuite::core::applyStderivTransform(stderivOrder, out.data(), nChan, nSamp, out.data(), stderivPartnerPtr,
            seed, stderivSetOffPtr, stderivSetMemPtr, stderivExprPtr);
    }
    return true;
}

// Row @p row's window starting at @p startSample, as realignCutStored cuts it,
// but from the row's extended record when it has one (RealignCut::ext): the
// recording does not hold that row.  False also when the start is more than
// the record's margin from where it was made, and for the all-pairs cut (the
// extended record is in the .spk's own space, it has no other transform).
static bool realignCutRow(const RealignCut& c, int64_t row, int64_t startSample, std::vector<int16_t>& out,
                          bool allPairs = false, int phase = 0)
{
    if (c.ext && neurofileio::spkxFind(*c.ext, row) >= 0) {
        if (allPairs || c.upFactor > 1) return false;
        out.assign(static_cast<size_t>(c.nChan) * static_cast<size_t>(c.nSamp), 0);
        return spkxcut::cutChannelMajor(c.ext, row, startSample + c.peakSamp0, out.data()) == spkxcut::Cut::Done;
    }
    return realignCutStored(c, startSample, out, allPairs, phase);
}

// -----------------------------------------------------------------------
// Compute new timestamps and sort cluster spikes by new timestamp
// -----------------------------------------------------------------------
// Two timestamp values are computed per spike:
//
//   extTs   — the realigned window position: extTs = oldTs + cumShift.
//             The .spk waveform is re-extracted from .fil/.dat at this
//             position (window [extTs - peakSamp0 ...]), which captures the
//             content that lands at peakSamp0 after the shift and avoids the
//             wrap-around artifact a circular shift produces at the edges.
//             extTs is ALSO what gets written to .res, to the .fet timestamp
//             column, and to the in-memory timestamp — so all four stay in
//             lock-step and the pipeline-wide invariant
//                 .spk[i] peak  ≡  .fil at .res[i]
//             holds.  nudge (and any other tool that re-reads .fil at the
//             .res offset) depends on this.  Writing the pre-shift detection
//             sample to .res instead — as an earlier revision did — left
//             .res pointing cumShift samples away from where the .spk window
//             actually sits, so the next nudge jumped by cumShift rather
//             than by the requested single sample.
//
//   resTs   — the spike's CURRENT .res value (i.e. where its .spk window
//             sits going into this pass).  Used only to seed extTs and for
//             the raw-source .spk-match verification below; it is NOT a
//             separate value persisted to .res.
//
// No reordering: each spike is written back to its own row (gidx), so row
// i of .res, of every method's .spk/.fet and of the .clu/.clc stays the
// same spike -- and the .res stays in time order: a spike moves only as far
// as the spikes of the rows on either side of it (resorder::keepInOrder,
// against @p allRes, the session's times).  One that would pass a neighbour
// has slipped -- locked onto another unit's spike colliding with it -- and is
// left where it was (its shift and phase undone), and reported.
static void realignNewTimes(const std::vector<int64_t>& clusterTs, std::vector<int>& cumShift,
                            const std::vector<int64_t>& allRes,
                            const std::vector<int64_t>& gidx, int upFactor, int phaseCol, Data* clusteringData,
                            std::vector<int64_t>& newTs, std::vector<int64_t>& resTs,
                            std::vector<int>& oldPhase, std::vector<int>& newPhase,
                            QTextStream& log, const std::function<void()>& emitFlush)
{
    const int64_t N = static_cast<int64_t>(clusterTs.size());
    newTs.assign(static_cast<size_t>(N), 0);     // = extTs (re-extract window + timestamp)
    resTs.assign(static_cast<size_t>(N), 0);     // current .res value (seeds extTs + verification)
    oldPhase.assign(static_cast<size_t>(N), 0);
    newPhase.assign(static_cast<size_t>(N), 0);
    for (int64_t i = 0; i < N; ++i) {
        resTs[static_cast<size_t>(i)]  = clusterTs[static_cast<size_t>(i)];
        if (upFactor > 1 && phaseCol >= 0) {
            // ticks -> whole samples for the .res, the rest the spike's phase
            const int ph = static_cast<int>(clusteringData->featureValue(
                static_cast<dataType>(gidx[static_cast<size_t>(i)] + 1), phaseCol + 1));
            int whole = 0, phase = 0;
            neurosuite::core::splitTicks(ph + cumShift[static_cast<size_t>(i)], upFactor, whole, phase);
            oldPhase[static_cast<size_t>(i)] = ph;
            newPhase[static_cast<size_t>(i)] = phase;
            newTs[static_cast<size_t>(i)] = clusterTs[static_cast<size_t>(i)] + whole;
        } else {
            newTs[static_cast<size_t>(i)]  = clusterTs[static_cast<size_t>(i)]
                + static_cast<int64_t>(cumShift[static_cast<size_t>(i)]);
        }
    }
    if (!allRes.empty()) {
        // (whole samples: two spikes in one sample are in order whatever their phases)
        const std::vector<std::size_t> slipped = resorder::keepInOrder(allRes, gidx, resTs, newTs);
        for (const std::size_t i : slipped) {
            cumShift[i] = 0;
            newPhase[i] = oldPhase[i];
        }
        if (!slipped.empty()) {
            QStringList rowsShown;
            for (std::size_t k = 0; k < slipped.size() && k < 10; ++k)
                rowsShown << QString::number(gidx[slipped[k]] + 1);
            log << "NOTE: " << slipped.size() << " spike(s) would have moved past the spike of the row before or after "
                   "them -- a slip onto a colliding spike --\n      and were left where they were (rows "
                << rowsShown.join(QStringLiteral(", ")) << (slipped.size() > 10 ? QStringLiteral(", ...") : QString())
                << ").\n";
            emitFlush();
        }
    }
    {
        // This cluster's spikes in file order: does any now precede the one
        // before it in time?
        std::vector<int64_t> byRow(static_cast<size_t>(N));
        std::iota(byRow.begin(), byRow.end(), int64_t{0});
        std::sort(byRow.begin(), byRow.end(), [&](int64_t a, int64_t b) {
            return gidx[static_cast<size_t>(a)] < gidx[static_cast<size_t>(b)];
        });
        int64_t nCrossed = 0;
        for (size_t k = 1; k < byRow.size(); ++k)
            if (newTs[static_cast<size_t>(byRow[k])] < newTs[static_cast<size_t>(byRow[k - 1])])
                ++nCrossed;
        if (nCrossed > 0) {
            log << "WARNING: " << nCrossed << " spike(s) of this cluster now come before the "
                   "previous spike of the same cluster in time.  Correlograms and ISI\n"
                   "         assume each cluster's rows are in time order: run Spikes > "
                   "Sort Spikes by Time after saving.\n";
            emitFlush();
        }
    }
}

// -----------------------------------------------------------------------
// Verify the stored .spk against the raw file before writing anything.
// Every spike this run moves is re-cut from the raw file; every other
// spike keeps its stored row.  Both are right only if the stored rows are
// the windows at their .res in this raw file (and this .spk's transform).
//
// Up to 64 of the cluster's spikes, spread over it, are classified (a row
// "is" a window when every element is within 1 of it, bar a stderiv
// window's first sample, which depends on the seed convention):
//   intact     the window at .res;
//   rolled     the window at .res - s rolled circularly by s,
//              row[t] = W(res - s)[(t + s) mod nSamp], |s| <= 3 nSamp:
//              what Klusters realign wrote before 2026-10-21, cumulated
//              over runs (CHANGELOG);
//   stale      the window at .res - s: .res moved, the row was not re-cut;
//   all-pairs  (stderiv only) the window at .res with the all-pairs,
//              unseeded derivative: KiloKlustaKwik's re-cuts;
//   unexplained none of these (another raw source or transform).
// Any explained mismatch, or more unexplained rows than intact ones,
// stops the run with the diagnosis; nothing is written.
//
// (filF is always open here: realign stops earlier without a raw file.)
// -----------------------------------------------------------------------
static bool realignVerifyStoredRows(const RealignCut& c, const std::vector<int64_t>& gidx,
                                    const std::vector<int16_t>& storedWav,
                                    const std::vector<int64_t>& resTs, const std::vector<int>& oldPhase,
                                    QTextStream& log, const std::function<void()>& emitFlush)
{
    const int nChan = c.nChan, nSamp = c.nSamp, peakSamp0 = c.peakSamp0, upFactor = c.upFactor;
    const size_t spkElems = static_cast<size_t>(nChan) * static_cast<size_t>(nSamp);
    const int64_t N = static_cast<int64_t>(resTs.size());
    const bool spkIsTransformed = c.spkIsTransformed;
    const QString& filPath = c.path;
    // (a row with an extended record is checked against it: realignCutRow)
    int64_t rowOfCut = -1;
    const auto cutStoredSpace = [&](int64_t startSample, std::vector<int16_t>& out, bool allPairs = false, int phase = 0) {
        return realignCutRow(c, rowOfCut, startSample, out, allPairs, phase);
    };
    // Whether two channel-major rows are the same window: every element within
    // 1 of the other, except, in a stderiv .spk, sample `seedAt` of each channel
    // (the window's first sample, which depends on the seed convention; -1 for
    // none).
    auto sameRow = [&](const int16_t* a, const int16_t* b, int seedAt) {
        if (!spkIsTransformed) seedAt = -1;
        for (int ci = 0; ci < nChan; ++ci)
            for (int t = 0; t < nSamp; ++t) {
                const int e = ci * nSamp + t;
                if (t != seedAt && std::abs(static_cast<int>(a[e]) - static_cast<int>(b[e])) > 1)
                    return false;
            }
        return true;
    };
    // RMS of (a - b) relative to the RMS of b, over one spike's elements.
    auto rmsRatioOf = [&](const int16_t* a, const int16_t* b) {
        double d2 = 0.0, b2 = 0.0;
        for (size_t e = 0; e < spkElems; ++e) {
            const double dv = static_cast<double>(a[e]) - static_cast<double>(b[e]);
            d2 += dv * dv;
            b2 += static_cast<double>(b[e]) * static_cast<double>(b[e]);
        }
        return b2 > 0.0 ? std::sqrt(d2 / b2) : 0.0;
    };

    const int maxRoll = 3 * nSamp;
    const int64_t nCheck = std::min<int64_t>(N, 64);
    int nIntact = 0, nRolled = 0, nStale = 0, nAllPairs = 0, nOther = 0, nOut = 0;
    int64_t firstBad = -1;
    double worstOther = 0.0;
    QMap<int, int> rolls, stales;
    std::vector<int16_t> cut, rolled(static_cast<size_t>(spkElems));
    for (int64_t k = 0; k < nCheck; ++k) {
        const int64_t i = (nCheck == N) ? k : k * N / nCheck;
        rowOfCut = gidx[static_cast<size_t>(i)];
        const int16_t* stored = storedWav.data()
            + static_cast<ptrdiff_t>(i) * static_cast<ptrdiff_t>(spkElems);
        // The window's first RAW sample (a super-sampled space's peak is in ticks).
        const int64_t start = resTs[static_cast<size_t>(i)]
            - static_cast<int64_t>(upFactor > 1 ? c.basePeak0 : peakSamp0);
        const int phase = oldPhase[static_cast<size_t>(i)];
        if (!cutStoredSpace(start, cut, false, phase)) { ++nOut; continue; }
        if (sameRow(cut.data(), stored, 0)) { ++nIntact; continue; }
        if (firstBad < 0) firstBad = i;
        const double rmsAtRes = rmsRatioOf(cut.data(), stored);
        bool found = false;
        // .res moved, row not rewritten: the window at .res - s itself.
        for (int sh = -maxRoll; sh <= maxRoll && !found; ++sh) {
            if (sh == 0 || !cutStoredSpace(start - sh, cut, false, phase)) continue;
            if (sameRow(cut.data(), stored, 0)) { ++nStale; ++stales[sh]; found = true; break; }
            // Older Klusters realign: that window rolled circularly by s.
            for (int ci = 0; ci < nChan; ++ci)
                for (int t = 0; t < nSamp; ++t)
                    rolled[static_cast<size_t>(ci * nSamp + t)] =
                        cut[static_cast<size_t>(ci * nSamp + (((t + sh) % nSamp) + nSamp) % nSamp)];
            // (the cut's first sample lands where (t + s) mod nSamp == 0)
            if (sameRow(rolled.data(), stored, ((-sh % nSamp) + nSamp) % nSamp)) {
                ++nRolled;
                ++rolls[sh];
                found = true;
            }
        }
        // KiloKlustaKwik's all-pairs re-cut, at .res.
        if (!found && spkIsTransformed && cutStoredSpace(start, cut, true)
            && sameRow(cut.data(), stored, 0)) {
            ++nAllPairs;
            found = true;
        }
        if (!found) {
            ++nOther;
            worstOther = std::max(worstOther, rmsAtRes);
        }
    }
    const int nChecked = static_cast<int>(nCheck) - nOut;
    const int nExplained = nRolled + nStale + nAllPairs;
    auto listOf = [](const QMap<int, int>& m) {
        QStringList l;
        for (auto it = m.cbegin(); it != m.cend(); ++it)
            l << QStringLiteral("%1 (x%2)").arg(it.key()).arg(it.value());
        return l.join(QStringLiteral(", "));
    };
    if (nChecked == 0) {
        log << "WARNING: could not verify raw source — no spike's extraction\n"
            << "  window fit within the raw file (all near boundaries).\n"
            << "  Proceeding without verification.\n";
        emitFlush();
    } else if (nExplained > 0 || nOther > nIntact) {
        log << "ERROR: raw source verification FAILED\n"
            << "  raw file: " << filPath << "\n"
            << "  checked " << nChecked << " of the cluster's " << N
            << " stored .spk rows against it (first mismatch: spike " << firstBad
            << ", ts=" << (firstBad >= 0 ? resTs[static_cast<size_t>(firstBad)] : 0) << "):\n"
            << "    the window at .res (intact):                  " << nIntact << "\n"
            << "    the window at .res - s, rolled by s:          " << nRolled << "\n"
            << "    the window at .res - s (.res moved, row not): " << nStale << "\n";
        if (spkIsTransformed)
            log << "    the window at .res, all-pairs stderiv:        " << nAllPairs << "\n";
        log << "    unexplained:                                  " << nOther;
        if (nOther > 0)
            log << "  (RMS difference up to " << QString::number(worstOther * 100.0, 'f', 1) << "%)";
        log << "\n";
        if (nRolled > 0)
            log << "  rolled by s = " << listOf(rolls) << "\n"
                << "  Rolled rows are what Klusters realign wrote before 2026-10-21\n"
                << "  (CHANGELOG).\n";
        if (nStale > 0)
            log << "  stale by s = " << listOf(stales) << "\n"
                << "  Stale rows: a step moved .res without re-cutting the .spk\n"
                << "  (KiloKlustaKwik's Phase-1.5 checkpoint does so without a .fil).\n";
        if (nAllPairs > 0)
            log << "  All-pairs rows: KiloKlustaKwik re-cut them with the all-pairs\n"
                << "  derivative, not this group's pattern (checkpoint / Phase 2b).\n";
        if (nExplained > 0)
            log << "  The .res times are kept; the stored waveforms are wrong.  Repair\n"
                << "  first: back up the .spk and the .fet files projected from it, turn\n"
                << "  on Preferences > Refinement > \"Re-extract spike waveforms from\n"
                << "  .fil on save\", Save, then re-project those .fet files from the\n"
                << "  rebuilt .spk.\n";
        else if (!c.extendedHint.isEmpty())
            log << c.extendedHint;
        if (nExplained == 0)
            log << "  Likely cause: .spk was extracted from a different raw source\n"
                << "  than the one on disk (e.g. .fil deleted and .dat used, or the\n"
                << "  raw file overwritten by a later stage), or with a different\n"
                << "  transform than this group's current pattern (was the session's\n"
                << "  sdiffPairs changed after extraction?).  Re-extract the\n"
                << "  waveforms (ndm_extractspikes) before retrying.\n";
        log << "  Aborting realignment; nothing was changed.\n";
        emitFlush();
        return false;
    } else {
        log << "Raw source verified: " << filPath << " — " << nIntact << " of "
            << nChecked << " sampled .spk rows are the windows at their .res";
        if (nOther > 0) log << " (" << nOther << " unexplained)";
        log << "\n";
        emitFlush();
    }
    return true;
}

// The new row of every spike of the cluster: the window re-cut from the recording
// at its new time when it moved (the stored window otherwise, and when the re-cut
// is not possible: the spike then stays where it was), the time, the feature
// row.  Reads only; returns how many moved spikes could not be re-cut.
static int64_t realignPlanRows(const RealignCut& c, Data* clusteringData,
                               const std::vector<int64_t>& gidx, const std::vector<int16_t>& storedWav,
                               const std::vector<int64_t>& resTs, const std::vector<int>& oldPhase,
                               int timeDim, int nFeatCols, int phaseCol,
                               const std::function<std::vector<int64_t>(int64_t, const int16_t*, int64_t)>& makeFetRow,
                               std::vector<int16_t>& wavBuf, std::vector<int>& cumShift,
                               std::vector<int64_t>& newTs, std::vector<int>& newPhase,
                               std::vector<KlustersDoc::PendingSpkRecord>& records)
{
    FILE* const filF = c.fil;
    const int64_t totalSamples = c.totalSamples;
    const int totalNbChan = c.totalNbChan, nChan = c.nChan, nSamp = c.nSamp, upFactor = c.upFactor;
    const QList<int>& groupChannels = c.groupChannels;
    const neurosuite::core::SpikeWindowSpec& upCut = c.upCut;
    const bool spkIsTransformed = c.spkIsTransformed, stderivSeeded = c.stderivSeeded;
    const neurosuite::core::SdiffOrder stderivOrder = c.stderivOrder;
    const int* stderivPartnerPtr = c.stderivPartner;
    const int* stderivSetOffPtr  = c.stderivSetOff;
    const int* stderivSetMemPtr  = c.stderivSetMem;
    const neurosuite::core::ChannelExprSet* stderivExprPtr = c.stderivExpr;
    const int peakSamp0 = c.peakSamp0;
    const size_t  spkElems      = static_cast<size_t>(nChan) * static_cast<size_t>(nSamp);
    const int64_t bytesPerSpike = static_cast<int64_t>(spkElems) * 2;
    const int64_t N = static_cast<int64_t>(gidx.size());
    using PendingSpkRecord = KlustersDoc::PendingSpkRecord;
    int64_t notRecut = 0;   // moved spikes whose window could not be re-cut: left in place
    for (int64_t j = 0; j < N; ++j) {
        const int64_t csIdx = j;                              // no reorder: each spike keeps its row
        const int64_t dest  = gidx[static_cast<size_t>(j)];
        int16_t* w = wavBuf.data()
            + static_cast<ptrdiff_t>(csIdx) * static_cast<ptrdiff_t>(spkElems);
        const int16_t* stored = storedWav.data()
            + static_cast<ptrdiff_t>(csIdx) * static_cast<ptrdiff_t>(spkElems);

        // A moved spike's window is cut afresh from the raw file at its new
        // time (extTs).  The rolled working copy in w is never written: if the
        // cut is impossible (window outside the file, seek or read failure)
        // the spike stays where it was, with its stored window and time.
        bool recut = false;
        // A row the recording does not hold is cut from its extended record (and,
        // past its margin or in a super-sampled space, stays where it is).
        const bool extended = c.ext && neurofileio::spkxFind(*c.ext, dest) >= 0;
        if (cumShift[static_cast<size_t>(csIdx)] != 0 && extended) {
            recut = upFactor == 1
                 && spkxcut::cutChannelMajor(c.ext, dest, newTs[static_cast<size_t>(csIdx)], w) == spkxcut::Cut::Done;
            if (!recut) {
                cumShift[static_cast<size_t>(csIdx)] = 0;
                newTs[static_cast<size_t>(csIdx)] = resTs[static_cast<size_t>(csIdx)];
                newPhase[static_cast<size_t>(csIdx)] = oldPhase[static_cast<size_t>(csIdx)];
                ++notRecut;
            }
        } else if (cumShift[static_cast<size_t>(csIdx)] != 0 && upFactor > 1) {
            // Super-sampled: through the extraction kernel at the new whole-sample
            // start and the new phase (margins, interpolation, transform in the
            // super-sampled domain), so the window is what a sync would cut.
            const int64_t startSample = newTs[static_cast<size_t>(csIdx)]
                                      - static_cast<int64_t>(upCut.peakSample);
            recut = recutWindowCM(filF, totalSamples, startSample, newPhase[static_cast<size_t>(csIdx)],
                                  upCut, w);
            if (!recut) {
                cumShift[static_cast<size_t>(csIdx)] = 0;
                newTs[static_cast<size_t>(csIdx)] = resTs[static_cast<size_t>(csIdx)];
                newPhase[static_cast<size_t>(csIdx)] = oldPhase[static_cast<size_t>(csIdx)];
                ++notRecut;
            }
        } else if (cumShift[static_cast<size_t>(csIdx)] != 0) {
            const int64_t startSample = newTs[static_cast<size_t>(csIdx)]
                                      - static_cast<int64_t>(peakSamp0);
            if (startSample >= 0 && startSample + nSamp <= totalSamples) {
                const std::int64_t rawOff = static_cast<std::int64_t>(startSample)
                                   * static_cast<std::int64_t>(totalNbChan)
                                   * static_cast<std::int64_t>(sizeof(short));
                std::vector<int16_t> rawFrame(static_cast<size_t>(nSamp * totalNbChan));
                if (neurosuite::core::fseek64(filF, rawOff, SEEK_SET) == 0
                    && fread(rawFrame.data(), sizeof(short), rawFrame.size(), filF)
                           == rawFrame.size()) {
                    // Channel-major raw window of the group's channels.
                    std::vector<int16_t> rawCM(static_cast<size_t>(nChan * nSamp));
                    for (int s = 0; s < nSamp; ++s)
                        for (int ci = 0; ci < nChan; ++ci)
                            rawCM[static_cast<size_t>(ci * nSamp + s)] =
                                rawFrame[static_cast<size_t>(s * totalNbChan + groupChannels[ci])];
                    // Into w in the .spk's own space: the stderiv transform when
                    // the .spk stores stderiv waveforms (Pipeline D), raw otherwise.
                    if (spkIsTransformed) {
                        std::vector<int16_t> seedBuf;
                        const int16_t* seed = !stderivSeeded ? nullptr : readStderivSeed(filF, rawOff, totalNbChan, groupChannels,
                            stderivOrder, stderivPartnerPtr, stderivSetOffPtr, stderivSetMemPtr, seedBuf, stderivExprPtr);
                        neurosuite::core::applyStderivTransform(stderivOrder, rawCM.data(), nChan, nSamp, w, stderivPartnerPtr,
                            seed, stderivSetOffPtr, stderivSetMemPtr, stderivExprPtr);
                    } else {
                        std::copy(rawCM.begin(), rawCM.end(), w);
                    }
                    recut = true;
                }
            }
            if (!recut) {
                cumShift[static_cast<size_t>(csIdx)] = 0;
                newTs[static_cast<size_t>(csIdx)] = resTs[static_cast<size_t>(csIdx)];
                ++notRecut;
            }
        }
        if (!recut) std::copy(stored, stored + spkElems, w);   // unmoved: the stored window

        const int64_t ts = newTs[static_cast<size_t>(csIdx)]; // extTs: re-extraction window AND .res/.fet/in-memory timestamp (kept consistent)

        // Capture original in-memory values before any update (needed for reject)
        PendingSpkRecord rec;
        rec.destPos = dest;
        rec.ts      = ts;
        rec.origTs  = static_cast<int64_t>(
            clusteringData->featureValue(
                static_cast<dataType>(dest + 1),
                static_cast<int>(timeDim)));  // timestamp is last dim
        rec.origFet.reserve(nFeatCols);
        for (int col = 0; col < nFeatCols; ++col)
            rec.origFet.append(
                clusteringData->featureValue(
                    static_cast<dataType>(dest + 1), col + 1));

        // .spk rows are sample-major on disk.

        // The .spk rows, as stored (sample-major): the new one, and the one it replaces.
        const auto recordOf = [&](const int16_t* channelMajor) {
            QByteArray bytes(static_cast<qsizetype>(bytesPerSpike), Qt::Uninitialized);
            // reinterpret_cast: the record's bytes are the .spk's int16 samples.
            int16_t* out = reinterpret_cast<int16_t*>(bytes.data());
            for (int s = 0; s < nSamp; ++s)
                for (int ch = 0; ch < nChan; ++ch)
                    out[s * nChan + ch] = channelMajor[ch * nSamp + s];
            return std::make_shared<const QByteArray>(std::move(bytes));
        };
        rec.spk     = recordOf(w);
        rec.origSpk = recut ? recordOf(stored) : rec.spk;

        rec.fetRow = makeFetRow(csIdx, w, ts);
        if (upFactor > 1 && phaseCol >= 0 && phaseCol < static_cast<int>(rec.fetRow.size()))
            rec.fetRow[static_cast<size_t>(phaseCol)] = newPhase[static_cast<size_t>(csIdx)];   // the phase column follows the move

        records.push_back(std::move(rec));
    }
    return notRecut;
}

// The mean waveform of the buffer (channel-major), as floats, for a caller that shows it.
static void realignMeanInto(const std::vector<int16_t>& wavBuf, int64_t N, size_t spkElems, QVector<float>& mean)
{
    mean.resize(static_cast<int>(spkElems));
    for (size_t e = 0; e < spkElems; ++e) {
        double acc = 0.0;
        for (int64_t i = 0; i < N; ++i)
            acc += wavBuf[static_cast<size_t>(i) * spkElems + e];
        mean[static_cast<int>(e)] = static_cast<float>(acc / N);
    }
}

// realignMode 3 (--align-centroid): reference-free per-spike centroid de-jitter -- the fiber-kit
// fiber_realign method='centroid'.  No template, no xcorr: each spike is shifted so its OWN circular
// energy centroid lands on the POPULATION's circular-mean centroid (perSpikeCentroidShifts, the shared
// realign_center math).  Fills cumShift and rolls wavBuf exactly as the xcorr passes would.  This is the aligner for clusters whose mean is too noisy to
// anchor the normalised xcorr -- the case the xcorr path leaves jittered.
static void realignCentroidShifts(std::vector<int16_t>& wavBuf, int nChan, int nSamp, std::vector<int>& cumShift)
{
    const int64_t N = static_cast<int64_t>(cumShift.size());
    const size_t spkElems = static_cast<size_t>(nChan) * static_cast<size_t>(nSamp);
    std::vector<double> energy(static_cast<size_t>(N) * nSamp, 0.0);
    for (int64_t i = 0; i < N; ++i) {
        const int16_t* w = wavBuf.data()
            + static_cast<ptrdiff_t>(i) * static_cast<ptrdiff_t>(spkElems);
        double* e = energy.data() + static_cast<size_t>(i) * nSamp;
        for (int ch = 0; ch < nChan; ++ch)
            for (int s = 0; s < nSamp; ++s) {
                const double v = w[static_cast<size_t>(ch * nSamp + s)];
                e[static_cast<size_t>(s)] += v * v;          // channel-summed per-sample energy
            }
    }
    std::vector<int> csh;
    realign_center::perSpikeCentroidShifts(energy.data(), static_cast<int>(N), nSamp, csh);
    for (int64_t i = 0; i < N; ++i) {
        const int s = csh[static_cast<size_t>(i)];
        cumShift[static_cast<size_t>(i)] = s;                // newTs = clusterTs + cumShift downstream
        if (s == 0) continue;
        realign_pass::rollSpike(wavBuf.data()
            + static_cast<ptrdiff_t>(i) * static_cast<ptrdiff_t>(spkElems),
            nChan, nSamp, s);                                // the xcorr passes' roll
    }
}

// What a realign did, for its entry in the curation log: the snapshots show the cluster
// before and after, not how many spikes moved or how far.
static void realignRecordDetails(CurationLogger* curationLogger, const std::vector<int>& cumShift,
                                 int nShifted, int64_t notRecut)
{
    const int64_t N = static_cast<int64_t>(cumShift.size());
    std::vector<int> mag; mag.reserve(static_cast<size_t>(N));
    double sum = 0.0; int mx = 0;
    for (int64_t i = 0; i < N; ++i) {
        const int s = cumShift[static_cast<size_t>(i)];
        if (s == 0) continue;
        mag.push_back(std::abs(s)); sum += s; mx = std::max(mx, std::abs(s));
    }
    std::sort(mag.begin(), mag.end());
    curationLogger->recordActionDetails({
        { QStringLiteral("edit"),             QStringLiteral("realign") },
        { QStringLiteral("outcome"),          QStringLiteral("applied") },
        { QStringLiteral("n_spikes"),         static_cast<qlonglong>(N) },
        { QStringLiteral("n_shifted"),        nShifted },
        { QStringLiteral("shifted_share"),    N > 0 ? static_cast<double>(mag.size()) / static_cast<double>(N) : 0.0 },
        { QStringLiteral("shift_abs_median"), mag.empty() ? 0 : mag[mag.size() / 2] },
        { QStringLiteral("shift_abs_max"),    mx },
        { QStringLiteral("shift_mean"),       mag.empty() ? 0.0 : sum / static_cast<double>(mag.size()) },
        { QStringLiteral("not_recut"),        static_cast<qlonglong>(notRecut) },
    });
}

// Per-phase wall-clock timing of one realign, opt-in via NS3_REALIGN_TIMING=1: one line per
// cluster (setup / compute / the write's parts / total), so that a batch can be checked for
// which phase grows.  The marks are elapsed ms of `timer`; gapMs is the time since the
// previous cluster's realign ended (the batch worker's own overhead between two).
struct RealignTiming {
    bool on = false;
    QElapsedTimer timer;
    qint64 setupMs = 0, computeMs = 0;
    qint64 wprepMs = 0, wopenMs = 0, wwriteMs = 0;     // after sort-prep, after open + verify, after the write
    long long gapMs = -1;
};
static void realignLogTiming(const RealignTiming& t, int clusterId, int64_t N,
                             QTextStream& log, const std::function<void()>& emitFlush)
{
    const qint64 _tot = t.timer.elapsed();
    log << "[timing] cluster " << clusterId
        << ": nspk=" << N
        << " gap=" << t.gapMs << "ms"
        << " setup=" << t.setupMs << "ms"
        << " compute=" << (t.computeMs - t.setupMs) << "ms"
        << " wsort=" << (t.wprepMs - t.computeMs) << "ms"
        << " wopen=" << (t.wopenMs - t.wprepMs) << "ms"
        << " wwrite=" << (t.wwriteMs - t.wopenMs) << "ms"
        << " wlog=" << (_tot - t.wwriteMs) << "ms"
        << " total=" << _tot << "ms";
    emitFlush();
    // Mirror to stderr so the line lands in the launching terminal too —
    // far easier to redirect/capture than the in-app realign output panel
    // (which is where the live log above goes).
    fprintf(stderr,
            "[timing] cluster %d: nspk=%lld gap=%lldms setup=%lldms "
            "compute=%lldms wsort=%lldms wopen=%lldms wwrite=%lldms "
            "wlog=%lldms total=%lldms\n",
            clusterId, static_cast<long long>(N), t.gapMs, static_cast<long long>(t.setupMs),
            static_cast<long long>((t.computeMs - t.setupMs)),
            static_cast<long long>((t.wprepMs - t.computeMs)),
            static_cast<long long>((t.wopenMs - t.wprepMs)),
            static_cast<long long>((t.wwriteMs - t.wopenMs)),
            static_cast<long long>((_tot - t.wwriteMs)), static_cast<long long>(_tot));
    fflush(stderr);
}

// The .fet row of one spike: its waveform projected onto the space's basis, the columns that
// are not projections carried over, the time last.  Without a usable basis the stored
// features are kept.
static std::vector<int64_t> realignFeatureRow(const neurosuite::core::PcaBasis& pca, int nChan, int nSamp,
                                              int timeDim, int nFeatCols, int nPcaFeats, int nExtraFeats,
                                              const std::vector<std::vector<int64_t>>& extraFeats,
                                              const std::vector<int64_t>& gidx, Data* clusteringData,
                                              int64_t csIdx, const int16_t* wav, int64_t ts)
{
    std::vector<int64_t> row(static_cast<size_t>(timeDim), int64_t{0});

    // wavBuf is loaded from .spkD which already stores the stderiv-
    // transformed waveform in channel-major layout [ch*nSamp+s].
    // For stderiv sessions pca.nCh = nChan-1 (last channel is linearly
    // dependent and excluded); for raw sessions pca.nCh = nChan.
    // Either way, project wav[ch * nSamp + recShift + j2] directly —
    // no second stderiv transform needed.
    // Same width rule as the refusal above: any basis no wider than the
    // group projects.  These two tests MUST agree -- a stricter test here
    // silently zero-fills rows the guard has already admitted, which is
    // the failure mode the guard exists to prevent.
    const bool canProject = pca.valid() && pca.nCh > 0 && pca.nCh <= nChan;

    if (canProject) {
        // Raw waveform, channel-major.  Centring and rounding belong to the
        // kernel, so this side only says where its samples live.
        klusters::projectSpikeOntoPca(
            pca,
            [&](int ch, int j) {
                return static_cast<double>(
                    wav[static_cast<size_t>(ch * nSamp + pca.recShift + j)]);
            },
            row.data());
        // Extra (non-PCA) feature columns copied verbatim
        for (int k = 0; k < nExtraFeats; ++k)
            row[static_cast<size_t>(nPcaFeats + k)] =
                extraFeats[static_cast<size_t>(csIdx)]
                           [static_cast<size_t>(k)];
    } else {
        // PCA unavailable: copy existing feature values from in-memory Data
        const dataType spikeRow =
            static_cast<dataType>(
                gidx[static_cast<size_t>(csIdx)] + 1);  // 1-based
        Q_ASSERT_X(clusteringData->isValidSpikeIndex(spikeRow),
                   "featureValue", "spikeRow out of range");
        for (int col = 0; col < nFeatCols; ++col)
            row[static_cast<size_t>(col)] =
                static_cast<int64_t>(
                    clusteringData->featureValue(spikeRow, col + 1));
    }

    // Last column is always the timestamp
    row[static_cast<size_t>(nFeatCols)] = ts;
    return row;
}

// The stderiv transform of the shown space: the order and, for a group extracted with a
// custom difference pattern, its per-channel operator.
struct RealignStderiv {
    neurosuite::core::SdiffOrder order = neurosuite::core::SdiffOrder::AllPairs;
    std::vector<int> partner, setOff, setMem;
    neurosuite::core::ChannelExprSet expr;
};
static RealignStderiv realignStderivSpec(const neurosuite::core::PcaBasis& pca, bool isStderivRealign,
                                         const QString& parameterFile, const QString& grpId, int nChan,
                                         int totalNbChan, const QString& fetMethod, QTextStream& log)
{
// Spatial-derivative order for the stderiv reprojection below, taken from the
// basis (PCAE Method) rather than hardcoded.  The three transform sites
// (candidate refine, raw-source verify, disk-write) all used a fixed all-pairs
// formula; the basis is the authority now (cf. the nudge flatten).  Fall back
// to all-pairs for a non-temporal-diff / invalid basis, which keeps every
// existing stderiv session byte-identical and never reaches the transform with
// a raw basis anyway.
neurosuite::core::SdiffOrder stderivOrder =
    neurosuite::core::hasTemporalDiff(pca.method)
        ? neurosuite::core::spatialOrder(pca.method)
        : neurosuite::core::SdiffOrder::AllPairs;

// A group extracted with a custom difference pattern has a basis whose
// method reports all-pairs (the PCAE cannot encode a pattern), so consult
// the session and reproject with the same per-channel operator the
// .spk/.fet were built with.  On any parse failure or channel-count
// mismatch we leave the basis order untouched (fall back to all-pairs)
// rather than misreproject or abort.
std::vector<int> stderivPartner, stderivSetOff, stderivSetMem;
neurosuite::core::ChannelExprSet stderivExpr;
if (isStderivRealign && !parameterFile.isEmpty()) {
    {
        const SdiffPattern sp = sdiffPatternForMethod(parameterFile, grpId, nChan,
                                                      totalNbChan, fetMethod);
        if (sp.applied) {
            stderivPartner  = sp.partner;
            stderivSetOff   = sp.setOff;
            stderivSetMem   = sp.setMem;
            stderivExpr     = sp.expr;
            stderivOrder    = sp.order;
            log << "custom difference pattern for group " << grpId
                << ": " << sp.spec << "\n";
        } else if (!sp.problem.isEmpty()) {
            log << "WARNING: group " << grpId << " sdiffPairs '"
                << sp.spec << "': " << sp.problem
                << "; reprojecting with all-pairs\n";
        }
    }
}
    RealignStderiv r;
    r.order = stderivOrder;
    r.partner = stderivPartner; r.setOff = stderivSetOff; r.setMem = stderivSetMem;
    r.expr = stderivExpr;
    return r;
}

bool KlustersDoc::realignSpikes(int clusterId, QString& logOut, int& nShifted,
                                std::function<void(const QString&,bool)> liveLog,
                                const QString& args,
                                QVector<float>* meanBefore,
                                QVector<float>* meanAfter,
                                QString* backupBase)
{
    nShifted = 0;
    logOut.clear();

    // Realign runs IN THE SHOWN SPACE: it aligns on that space's waveforms and
    // basis, rewrites that space's .spk/.fet working copies and the shared .res,
    // and every other space -- the .clu's own included -- follows the moved
    // spikes afterwards (followMovedSpikes).  The shown space's working set must
    // be in place (workingSetOf, seeded by the app before the job starts) and
    // loaded: a borrowed space whose Data still reads the committed files is
    // refused.  A _D lag space reads its waveform space's .spk, so the alignment
    // is the one that space would get: the same waveforms, the same template;
    // only the PCA refinement needs that space's basis (realignLagRefineBasis),
    // the lag basis being PC1 at three lags, not a basis to refine lags against.
    // The moved spikes are re-projected through the lag space's own basis, an
    // ordinary PCAE basis on a widened window.
    QString wsErr;
    const SpaceFiles ws = workingSetOf(activeMethod, &wsErr, /*seed*/ false);
    if (!ws.valid) {
        logOut = tr("Realign: the %1 space has no working copies to write (%2).\n").arg(activeMethod, wsErr);
        if (liveLog) liveLog(logOut, true);
        return false;
    }
    const bool lagSpace = neurosuite::custody::parseMethodToken(activeMethod.toStdString()).lag >= 1;
    if (!ws.isOrigin) {
        // A detached space (no basis: a per-spike table such as .fet.manifold) has
        // no features to re-project: align in a waveform space.
        for (const FeatureSpace& s : availableFeatureSpaces())
            if (s.method == activeMethod && !s.projection) {
                logOut = tr("Realign does not run in the %1 space: its features are not a projection of waveforms "
                            "(no basis); show a waveform space (%2) first.\n")
                             .arg(activeMethod, QString::fromStdString(neurosuite::custody::methodOfLive(ws.spkCommitted.toStdString())));
                if (liveLog) liveLog(logOut, true);
                return false;
            }
    }
    if (!ws.isOrigin && (activeSpkPath != ws.spkWork || activeFetPath != ws.fetWork)) {
        logOut = tr("Realign: the %1 space is shown from its saved files, not its working copies; "
                    "reload it first (the app does this before a realign).\n").arg(activeMethod);
        if (liveLog) liveLog(logOut, true);
        return false;
    }

    // The stages, in order (the functions above this one and in libklustersshared):
    //   the space and its files; the settings; the cluster's rows; the basis and the
    //   stderiv transform; reading (realign_io); the shifts -- the centroid de-jitter or
    //   the xcorr passes (realign_pass), the PCA refinement (realignPcaRefineSearch), the
    //   RMS recenter -- and their statistics; the plan -- the new times
    //   (realignNewTimes), the check of the stored rows against the recording
    //   (realignVerifyStoredRows), the new rows (realignPlanRows); then the application
    //   (realignApplyRows), the first thing that changes anything, and its bookkeeping.

    // Snapshot the cluster before any waveform data is modified.  During an
    // Align-All batch the centroid pass this triggers is served from a
    // batch-scoped cache (see beginRealignBatchLog), so per-cluster logging
    // stays cheap and the log streams cluster-by-cluster.
    logBefore(CurationLogger::ActionType::REALIGN, QList<int>{ clusterId });
    // Every way out below that is not the commit at the end (a refusal, a failed
    // verification, an empty cluster) used to leave this entry open: before-only
    // lines with nothing saying the realign was not applied, and the block still
    // open for the next action's logAfter to land on.  Close it with the outcome.
    struct RealignLogClose {
        KlustersDoc* doc; bool committed = false;
        ~RealignLogClose() { if (!committed) doc->closeUnappliedRealignLog(); }
    } realignLogClose{ this };

    // Helper: emit live if callback provided, otherwise buffer in logOut for later.
    auto emitLine = [&](const QString& line, bool isError = false) {
        if (liveLog) {
            // Split on newlines so each physical line is a separate widget row.
            const QStringList parts = line.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            for (const QString& p : parts)
                liveLog(p, isError);
        } else {
            logOut += line;
        }
    };

    // Convenience: write a formatted line (same interface as QTextStream).
    // We build a local QString and flush via emitLine.
    // Use a lambda that returns a helper object supporting operator<<.
    // Simpler: just write directly with emitLine.
    // We keep a local QTextStream on a buffer and flush after each statement.
    QString _lineBuf;
    QTextStream log(&_lineBuf);
    // After each log << ... << "\n"; call emitFlush() to push it live.
    auto emitFlush = [&]() {
        if (!_lineBuf.isEmpty()) {
            emitLine(_lineBuf);
            _lineBuf.clear();
        }
    };
    // Whatever is written and not yet sent goes out when the function returns: most of the
    // refusals below write their reason and return at once.
    struct FlushOnReturn {
        std::function<void()> flush;
        ~FlushOnReturn() { flush(); }
    } flushOnReturn{ emitFlush };

    // Per-phase wall-clock timing, opt-in via NS3_REALIGN_TIMING=1 (RealignTiming).
    RealignTiming timing;
    timing.on = qEnvironmentVariableIsSet("NS3_REALIGN_TIMING");
    timing.timer.start();
    {
        const long long nowMs = static_cast<long long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        timing.gapMs = (realignPrevEndMs >= 0) ? (nowMs - realignPrevEndMs) : -1;
    }

    // The parent clustering, not data(): this runs on the realign worker, while the GUI thread may
    // switch the shown layer (setActiveClustering).  Both layers have the same geometry.
    const Data& d         = parentData();
    const int   nChan     = d.nbOfChannels();
    const int   nSamp     = d.nbSamplesPerWaveform();
    const int   peakSamp  = d.peakSampleIndex(); // 1-based index from .par.N / parameter file
    const int   peakSamp0 = peakSamp - 1;        // 0-based waveform index
    const int   timeDim   = d.timeDimension();  // = nDimensions from .fet header
    const int   nFeatCols = timeDim - 1;        // feature columns, last col is ts
    // A super-sampled space: nSamp and peakSamp are factor x the recording's; a
    // lag found here is in TICKS, the .res moves by whole samples and the rest is
    // the spike's phase (the .fet's last feature column), which the re-cut honours.
    const int   upFactor  = d.supersampleFactor();
    const int   phaseCol  = supersamplePhaseColumn();     // 0-based feature column, -1 when not super-sampled

    // -----------------------------------------------------------------------
    // Parse configurable parameters from args string.
    // Supported: --threshold F  --iterations N  --maxshift N  --topchannels N
    //            --pca-refine  --recenter-rms  --rmin F  --align-centroid  --align-peak
    // Defaults:  threshold=0.10  iterations=2  maxshift=peakSamp/2  rmin=0.40
    // -----------------------------------------------------------------------
    int   maxShift  = std::max(1, peakSamp0 / 2);
    float minScore  = 0.10f;
    int   nIter     = 2;
    int   nTopChan  = 0;   // 0 = use all channels (legacy behaviour)
    bool  pcaRefine = false;   // patch82: second-pass PCA-energy-max alignment
    bool  rmsRecenter = false; // post-alignment RMS circular group-recenter
    float rMin        = 0.4f;  // min mean-resultant-length to trust the centroid
    bool  alignCentroid = false; // realignMode 3: per-spike reference-free centroid de-jitter (no xcorr)
    bool  alignPeak = false;     // --align-peak: each spike on its own peak, on its own top channels (no xcorr)
    RealignKernel kernel = RealignKernel::None;   // --kernel: the correlation window (collision guard)
    int   kernelWidth = std::max(2, peakSamp0 / 2);   // --kernel-width, samples each side of the target
    const int autoShift = maxShift;
    const int autoKernelWidth = kernelWidth;
    parseRealignArgs(args, maxShift, minScore, nIter, nTopChan,
                     pcaRefine, rmsRecenter, rMin, alignCentroid, alignPeak, kernel, kernelWidth);
    // The preference's cap is in SAMPLES; in a super-sampled space the search
    // runs in ticks, so the same cap is factor x as many ticks (the automatic
    // cap, peak/2, is already in the space's own ticks).  The kernel width the
    // same way.
    if (maxShift != autoShift && upFactor > 1) maxShift *= upFactor;
    if (kernelWidth != autoKernelWidth && upFactor > 1) kernelWidth *= upFactor;
    if (kernelWidth > nSamp - 1) kernelWidth = nSamp - 1;

    // Clamp maxShift to the waveform width.  --maxshift is parsed with only a
    // >=1 lower bound, so a user value >= nSamp makes the circular roll index
    // (t + s + nSamp) % nSamp go negative (out-of-bounds read); the PCA-refine
    // and xcorr passes size their buffers from maxShift too.  nSamp-1 keeps
    // every shifted index in [0, nSamp).
    if (maxShift > nSamp - 1) maxShift = nSamp - 1;
    if (maxShift < 1)         maxShift = 1;

    const QString dir   = documentDirectory();
    const QString base  = documentBaseName();
    const QString grpId = currentElectrodeGroupID();

    // Read from the pending file when it exists (i.e. after at least one
    // unsaved realignment pass), otherwise fall back to the original.
    // Writing always targets the pending files (see spkW/resW/fetW below).
    // If we always read from the originals, a second realignment pass would
    // load pre-aligned waveforms, xcorr them against the updated template,
    // find the same non-zero lags all over again, and write them back —
    // pushing late spikes further forward and early spikes further backward.
    // The shown space's working copies (SpaceFiles): written in place below.
    const QString spkPath = ws.spkWork;
    const QString resPath = QFileInfo::exists(pendingResPath) ? pendingResPath : origResPath;   // the shared .res
    const QString fetPath = ws.fetWork;

    // The raw recording every moved spike's window is re-cut from: the
    // session's .fil, else .dat (rawRecordingPath, as re-extract and the
    // follow use).  It was once derived by cutting two suffixes off spkPath,
    // which only worked for an untagged, non-pending S.spk.N; with the
    // .pending copy (always there after open) or a method-tagged name it
    // pointed at no file, and the write fell back to the circularly rolled
    // working copy (docs: claude/klusters-realign-wraparound-2026-10-21).
    // Without the raw file realign cannot keep .spk[i] == raw at .res[i], so
    // it refuses before computing or writing anything.
    const QString rawPath = rawRecordingPath();
    if (!QFileInfo::exists(rawPath)) {
        log << "ERROR: no raw recording for this session (" << rawPath
            << ", or the .fil beside it).  Realign moves spike times and re-cuts\n"
            << "  their windows from it; without it the .spk would no longer match\n"
            << "  the .res.  Nothing was changed.\n";
        emitFlush();
        return false;
    }
    // Pipeline detection — decouple .spk storage format from .fet feature
    // space.  These are orthogonal signals in Pipeline C (raw .spk + stderiv
    // .fetD/.pcaD) and only coincide in Pipeline A (both raw) and Pipeline D
    // (both stderiv).  Conflating them corrupts .fetD under Pipeline C by
    // selecting the raw-space .pca basis and skipping the stderiv transform
    // during feature reprojection.
    //
    //   spkIsTransformed — .spk stores stderiv waveforms (Pipeline D).
    //                      When writing back, apply applyStderivTransform
    //                      to the raw extraction so .spk stays in stderiv
    //                      space.  For raw .spk (Pipeline A, C) write the
    //                      untransformed waveform.
    //   fetIsStderiv    — .fet features are in stderiv space, built on the
    //                      stderiv .pca basis.  Select .pca.stderiv.N and apply
    //                      the stderiv transform to the raw waveform before
    //                      projecting onto eigenvectors.
    // Chain-of-custody, but the two flags are INDEPENDENT (Pipeline-C): they are
    // read off the artifacts actually resolved, not from one shared method.
    //   spkIsTransformed — true only if the resolved .spk is itself a stderiv
    //     file; with a shared raw .spk it is false even for a stderiv sort.
    //   fetIsStderiv     — true if the resolved .fet is stderiv-space (the
    //     feature space the sort was done in), which selects the stderiv .pca
    //     basis and transforms the raw waveform before projecting.
    // ... read off the SHOWN space's files (SpaceFiles), not the .clu's.
    const QString fetMethod = ws.method;
    const bool spkIsTransformed = ws.spkTransformed;
    const bool fetIsStderiv     = ws.fetStderiv;
    // Kept as alias for existing legacy-named uses in this function that
    // really want the feature-space flag, not the .spk storage flag.
    const bool isStderivRealign = fetIsStderiv;
    // Basis follows the feature space (.pca of the shown space).
    const QString pcaPath = ws.pcaPath;
    const QString pcaDPath_ra = pcaPath;  // retained name for logging below
    log << "Realign of cluster " << clusterId << " in the " << ws.method << " space"
        << (ws.isOrigin ? " (the .clu's own)" : " (shown; the .clu is in " + originMethod + ")") << "\n";

    for (const QString& p : {spkPath, resPath, fetPath}) {
        if (!QFileInfo::exists(p)) {
            log << "ERROR: missing file: " << p << "\n";
            return false;
        }
    }

    log << "Cluster " << clusterId
        << "  nChan=" << nChan << "  nSamp=" << nSamp
        << "  nFeatCols=" << nFeatCols
        << "  timeDim=" << timeDim
        << "  maxShift=+-" << maxShift
        << "  topChan=" << (nTopChan > 0 ? QString::number(nTopChan)
                                         : QStringLiteral("all"))
        << "  kernel=" << (kernel == RealignKernel::None ? QStringLiteral("none (whole window)")
                         : kernel == RealignKernel::Template ? QStringLiteral("template energy")
                         : (kernel == RealignKernel::Gauss ? QStringLiteral("gauss") : QStringLiteral("hann"))
                           + QStringLiteral(" +-") + QString::number(kernelWidth)
                           + (upFactor > 1 ? QStringLiteral(" ticks") : QStringLiteral(" samples")))
        << "  backend=" << (kernel == RealignKernel::None ? XcorrDispatch::backendName() : "OpenMP CPU (weighted)") << "\n";
    emitFlush();

    // -----------------------------------------------------------------------
    // Cluster spike indices
    // -----------------------------------------------------------------------
    // Resolve the selected cluster from the ACTIVE layer: the parent normally, or a
    // child when a child is shown (childScopeActive).  data() == clusteringData unless a
    // child is active, so the parent / Align-All paths are byte-for-byte unchanged; this lets
    // realign target a single microfiber whose spikes scatter relative to its parent's mean.
    SortableTable spkTable;
    if (!data().spikePositions(clusterId, spkTable)) {
        log << "ERROR: cluster " << clusterId << " not found.\n";
        return false;
    }
    const int64_t nInCluster = static_cast<int64_t>(spkTable.nbOfColumns());
    if (nInCluster == 0) { log << "Cluster is empty.\n"; emitFlush(); return true; }
    log << nInCluster << " spikes in cluster.\n";
    emitFlush();

    // gidx[i] = 0-based global file index of cluster spike i
    std::vector<int64_t> gidx(static_cast<size_t>(nInCluster));
    for (int64_t i = 0; i < nInCluster; ++i)
        gidx[static_cast<size_t>(i)] =
            static_cast<int64_t>(spkTable(1, static_cast<dataType>(i + 1))) - 1;

    // A PART of the cluster (setRealignParts: the spikes a merge put under a larger
    // cluster) is aligned to the mean of the cluster's other spikes, which do not
    // move: from here on the "cluster" is that part, and the passes get the others'
    // mean as their template.  That mean is of a sample of the others, evenly spread.
    std::vector<int16_t> partReference;                     // channel-major; empty: the usual realign
    {
        std::vector<int64_t> partRows;
        {
            QMutexLocker lk(&realignPartsMutex);
            const auto it = realignParts.find(clusterId);
            if (it != realignParts.end()) { partRows = std::move(it.value()); realignParts.erase(it); }
        }
        if (!partRows.empty()) {
            std::sort(partRows.begin(), partRows.end());
            std::vector<int64_t> moving, others;
            for (int64_t g : gidx)
                (std::binary_search(partRows.begin(), partRows.end(), g) ? moving : others).push_back(g);
            if (moving.empty() || others.empty()) {
                log << "Part realign asked for, but " << (moving.empty() ? "none of its rows is" : "every spike is")
                    << " in the cluster: the whole cluster is realigned.\n";
            } else {
                constexpr size_t maxSample = 4000;
                std::vector<int64_t> sample;
                const size_t step = std::max<size_t>(1, others.size() / maxSample);
                for (size_t k = 0; k < others.size() && sample.size() < maxSample; k += step) sample.push_back(others[k]);
                std::vector<int16_t> ref;
                const realign_io::Outcome read =
                    realign_io::readWaveforms(spkPath.toLocal8Bit().toStdString(), sample, nChan, nSamp, ref);
                if (!read.ok) {
                    log << "ERROR: cannot read the waveforms the part is aligned to (" << spkPath << ").  Nothing was changed.\n";
                    emitFlush();
                    return false;
                }
                const size_t elems = static_cast<size_t>(nChan) * static_cast<size_t>(nSamp);
                std::vector<int64_t> sum(elems, 0);
                for (size_t i = 0; i < sample.size(); ++i)
                    for (size_t k = 0; k < elems; ++k) sum[k] += ref[i * elems + k];
                partReference.resize(elems);
                for (size_t k = 0; k < elems; ++k)
                    partReference[k] = static_cast<int16_t>(sum[k] / static_cast<int64_t>(sample.size()));
                log << "Part realign: " << moving.size() << " spike(s) are aligned to the mean of the cluster's "
                    << others.size() << " other(s) (of " << sample.size() << " of them), which do not move.\n";
                gidx = std::move(moving);
                if (rmsRecenter) {
                    rmsRecenter = false;
                    log << "  (no RMS recenter: it would move the part as a group, away from the others)\n";
                }
                emitFlush();
            }
        }
    }
    const int64_t N = static_cast<int64_t>(gidx.size());

    // -----------------------------------------------------------------------
    // No backup needed: writes are deferred until saveDocument() is called.
    // -----------------------------------------------------------------------
    if (backupBase) *backupBase = QString();  // kept for API compatibility

    // -----------------------------------------------------------------------
    // Load PCA eigenvectors (per-channel basis)
    // -----------------------------------------------------------------------
    // Load PCA eigenvectors (per-channel basis)
    // -----------------------------------------------------------------------
    // Resolution, validation, caching, the channel-width rule and its logging
    // all live in resolveRealignBasis() now; see it for why the width rule is
    // "no wider than the group" rather than an exact count.
    const RealignBasis _basis = resolveRealignBasis(
        pcaPath, pcaDPath_ra, isStderivRealign, grpId, clusterId,
        nChan, nSamp, nFeatCols, log, emitFlush);
    PcaBasis  pca         = _basis.basis;
    const int nPcaFeats   = _basis.nPcaFeats;
    const int nExtraFeats = _basis.nExtraFeats;
    if (!_basis.usable) {
        emitFlush();
        return false;
    }


    // The stderiv transform of this space (order, custom difference pattern).
    const RealignStderiv stderiv = realignStderivSpec(pca, isStderivRealign, parameterFile, grpId, nChan,
                                                      d.getTotalNbChannels(), fetMethod, log);
    const neurosuite::core::SdiffOrder stderivOrder = stderiv.order;
    const int* stderivPartnerPtr = stderiv.partner.empty() ? nullptr : stderiv.partner.data();
    const int* stderivSetOffPtr  = stderiv.setOff.empty()  ? nullptr : stderiv.setOff.data();
    const int* stderivSetMemPtr  = stderiv.setMem.empty()  ? nullptr : stderiv.setMem.data();
    const neurosuite::core::ChannelExprSet* stderivExprPtr = stderiv.expr.empty() ? nullptr : &stderiv.expr;

    // -----------------------------------------------------------------------
    // Load cluster waveforms from binary .spk (int16, no header)
    // Layout: spike 0 samples, spike 1 samples, ...
    // Each spike: nChan * nSamp int16 values
    // -----------------------------------------------------------------------
    const size_t  spkElems      = static_cast<size_t>(nChan)
                                * static_cast<size_t>(nSamp);
    const int64_t bytesPerSpike = static_cast<int64_t>(spkElems) * 2;

    log << "Loading " << N << " waveforms ("
        << (N * bytesPerSpike / (1024*1024)) << " MB)...\n";
    emitFlush();

    // The cluster's rows of the .spk, channel-major ([ch * nSamp + s]: the passes' and
    // XcorrDispatch's layout; the file is sample-major).  realignio.h.
    const auto logReadLines = [&](const realign_io::Outcome& o) {
        for (const std::string& line : o.lines) log << QString::fromStdString(line) << "\n";
    };
    std::vector<int16_t> wavBuf;
    {
        const realign_io::Outcome read =
            realign_io::readWaveforms(spkPath.toLocal8Bit().toStdString(), gidx, nChan, nSamp, wavBuf);
        if (read.cannotOpen) log << "ERROR: cannot open " << spkPath << "\n";
        logReadLines(read);
        if (!read.ok) return false;
    }
    log << "Waveforms loaded.\n";
    emitFlush();

    // The stored windows, unrolled (channel-major).  The shift passes roll
    // wavBuf circularly as a working copy; what is written is either a fresh
    // cut from the raw file at the new time or, for a spike that does not
    // move (or cannot be re-cut), this stored row at its old time.
    const std::vector<int16_t> storedWav = wavBuf;

    // A collision row is MEASURED on its corrected record (the partner unit's
    // spike subtracted, klustersdoc_spkc.cpp): with the partner in it, the lag
    // that fits the unit's mean best is pulled toward the partner.  Only the
    // working copy changes -- what is written is the stored row or a fresh cut
    // from the recording, never this -- and the corrected rows are rebuilt at
    // the new times when the realign is done.  Not while the corrected rows
    // wait for a rebuild (they would be of another clustering).
    std::vector<char> measuredCorrected(static_cast<size_t>(N), 0);
    {
        const std::shared_ptr<const Data::ClusteringSnapshot> snap = clusteringData->currentSnapshot();
        qint64 n = 0;
        if (snap && snap->spkcOverlay && !collisionRowsOutdated()) {
            for (int64_t i = 0; i < N; ++i) {
                const auto it = snap->spkcOverlay->records.constFind(
                    static_cast<qint64>(gidx[static_cast<size_t>(i)] * bytesPerSpike));
                if (it == snap->spkcOverlay->records.constEnd()
                    || static_cast<int64_t>((*it)->size()) != bytesPerSpike) continue;
                // reinterpret_cast: the record's bytes are the .spk's int16 samples, sample-major.
                const int16_t* src = reinterpret_cast<const int16_t*>((*it)->constData());
                realign_io::toChannelMajor(src, nChan, nSamp,
                    wavBuf.data() + static_cast<ptrdiff_t>(i) * static_cast<ptrdiff_t>(spkElems));
                measuredCorrected[static_cast<size_t>(i)] = 1;
                ++n;
            }
        }
        if (n > 0)
            log << n << " collision row(s) measured on their corrected record (partner subtracted)\n";
        realignRowsMeasuredCorrected = static_cast<int>(n);
    }
    // A row the recording does not hold (a residual spike's: a window less another
    // unit's spike) is re-cut from its extended record (formats/spkx.md), never from
    // the recording.  The PCA refine's candidates are cuts from the recording, so such
    // a row keeps the lag the shift passes gave it, like a collision row.
    const std::shared_ptr<const neurofileio::SpkxFile> extRecords = extendedRecords(featureMethod(ws.spkCommitted));
    std::vector<char> notRefined = measuredCorrected;
    if (extRecords) {
        qint64 n = 0;
        for (int64_t i = 0; i < N; ++i)
            if (neurofileio::spkxFind(*extRecords, gidx[static_cast<size_t>(i)]) >= 0) { notRefined[static_cast<size_t>(i)] = 1; ++n; }
        if (n > 0)
            log << n << " row(s) not in the recording (residual spikes), re-cut from their extended record (.spkx, +-"
                << extRecords->margin << " samples)\n";
    }

    // Capture before-mean in channel-major order for the review dialog.
    if (meanBefore) realignMeanInto(wavBuf, N, spkElems, *meanBefore);

    // -----------------------------------------------------------------------
    // The cluster's times (.res) and its feature columns that are not projections
    // (.fet; carried over unchanged when the row is rewritten).  realignio.h.
    // -----------------------------------------------------------------------
    std::vector<int64_t> clusterTs;
    std::vector<std::vector<int64_t>> extraFeats;      // [spike][column]
    {
        const realign_io::Outcome read = realign_io::readTimesAndExtraFeatures(
            resPath.toLocal8Bit().toStdString(), fetPath.toLocal8Bit().toStdString(),
            gidx, timeDim, nPcaFeats, nExtraFeats, clusterTs, extraFeats);
        if (read.cannotOpen) log << "ERROR: cannot open " << (read.cannotOpen == 1 ? resPath : fetPath) << "\n";
        logReadLines(read);
        if (!read.ok) return false;
    }

    // Seed convention of this stderiv .spk (see detectSpkSeeding): every
    // re-cut stderiv window below follows the file, so rewritten spikes and the
    // PCA basis fit on the file stay consistent.
    bool stderivSeeded = true;
    if (spkIsTransformed && upFactor == 1) {       // a super-sampled .spk's sample 0 is an interpolated tick
        const auto conv = detectSpkSeeding(
            rawPath, clusteringData->getTotalNbChannels(),
            clusteringData->getCurrentChannels(), nSamp, peakSamp0, stderivOrder,
            stderivPartnerPtr, stderivSetOffPtr, stderivSetMemPtr, stderivExprPtr, N,
            [&](int64_t i) { return clusterTs[static_cast<size_t>(i)]; },
            [&](int64_t i, int ci) {
                return wavBuf[static_cast<size_t>(i) * spkElems
                              + static_cast<size_t>(ci) * static_cast<size_t>(nSamp)]; });
        stderivSeeded = (conv != neurosuite::core::StderivSeeding::Zero);
        log << "stderiv .spk seed convention: "
            << (conv == neurosuite::core::StderivSeeding::Previous ? "previous sample"
                : conv == neurosuite::core::StderivSeeding::Zero   ? "zero (older extractor)"
                                                                   : "undetermined, using previous sample")
            << "\n";
    }

    // -----------------------------------------------------------------------
    // Iterative xcorr alignment on waveform buffer
    // -----------------------------------------------------------------------
    std::vector<int>   cumShift(static_cast<size_t>(N), 0);
    std::vector<float> bestScore(static_cast<size_t>(N), 0.0f);

    // realignMode 3: the per-spike centroid de-jitter in place of the xcorr passes.
    if (alignCentroid) {
        realignCentroidShifts(wavBuf, nChan, nSamp, cumShift);
        nIter = 0;
        log << "  centroid: per-spike reference-free centroid de-jitter (no template)\n";
    }
    // --align-peak (the noise and artifact clusters): each spike rolled so the peak of its own
    // summed |amplitude| on its own top channels lands on the alignment sample.  No template:
    // such a cluster holds many units' spikes, so its mean is nothing to align to.
    if (alignPeak && !alignCentroid) {
        realign_pass::peakShifts(wavBuf.data(), N, nChan, nSamp, peakSamp0, maxShift, nTopChan, cumShift);
        nIter = 0;
        log << "  peak: each spike on its own peak, on its "
            << (nTopChan > 0 && nTopChan < nChan ? QString::number(nTopChan) + QStringLiteral(" largest channel(s)")
                                                 : QStringLiteral("channels (all)"))
            << ", within +-" << maxShift << " (no template)\n";
    }

    // The xcorr passes themselves are the library's (realign_pass.h): template, pre-roll,
    // top-K mask, correlation window, per-spike lag, roll -- on wavBuf, in place.
    if (nIter > 0) {
        realign_pass::Options passOptions;
        passOptions.peakSample  = peakSamp0;
        passOptions.maxShift    = maxShift;
        passOptions.minScore    = minScore;
        passOptions.iterations  = nIter;
        passOptions.topChannels = nTopChan;
        passOptions.kernel      = kernel;
        passOptions.kernelWidth = kernelWidth;
        passOptions.reference   = partReference.empty() ? nullptr : partReference.data();
        realign_pass::Result pass;
        const bool passOk = realign_pass::clusterShifts(wavBuf.data(), N, nChan, nSamp, passOptions, pass);
        for (size_t k = 0; k < pass.moved.size(); ++k)
            log << "  iter " << (k + 1) << ": " << pass.moved[k] << " shifted\n";
        if (!passOk) {
            log << "ERROR: XcorrDispatch rc=" << pass.error << "\n";
            return false;
        }
        cumShift  = std::move(pass.shift);
        bestScore = std::move(pass.score);
    }

    for (int64_t i = 0; i < N; ++i)
        if (cumShift[static_cast<size_t>(i)] != 0) ++nShifted;
    log << nShifted << " spike(s) shifted.\n";
    emitFlush();

    // -----------------------------------------------------------------------
    // The PCA refinement (--pca-refine): see realignRefineBasis and
    // realignPcaRefineSearch above.  It moves cumShift and replaces the moved
    // spikes' rows of wavBuf by their windows at the new time.  Skipped, with a
    // line in the log, when the basis did not load or the recording cannot be
    // opened.
    // In a _D lag space it scores on the waveform space's basis; without one it
    // is skipped and the xcorr alignment stands.
    const PcaBasis refineOn = !pcaRefine ? PcaBasis{}
                            : lagSpace   ? realignLagRefineBasis(
                                               QString::fromStdString(neurosuite::custody::methodPath(
                                                   (QFileInfo(docUrl).absolutePath() + QDir::separator() + baseName).toStdString(), "pca",
                                                   neurosuite::custody::waveformToken(activeMethod.toStdString()),
                                                   electrodeGroupID.toInt())),
                                               pca, nChan, nSamp, log)
                            : pca;
    if (pcaRefine && refineOn.valid()) {
        const PcaBasis pcaRef = realignRefineBasis(refineOn, channelSelection, kernel, kernelWidth, peakSamp0,
                                                   nSamp, nChan, wavBuf, N, log);

        log << "PCA-projection refine pass: search ±" << maxShift
            << " samples, "
            << refineOn.nCh << " channels × " << refineOn.nComp << " components\n";
        emitFlush();

        const int totalNbChanP82 = clusteringData->getTotalNbChannels();
        const QList<int>& groupChannelsP82 = clusteringData->getCurrentChannels();
        const QString& filPathP82 = rawPath;
        FILE* filFp82 = fopen(filPathP82.toLocal8Bit().constData(), "rb");
        if (!filFp82) {
            log << "  WARNING: cannot open " << filPathP82
                << " for PCA-refine — skipping.\n";
            emitFlush();
        } else {
            const int64_t totalSamplesP82 =
                static_cast<int64_t>(QFileInfo(filPathP82).size())
              / (static_cast<int64_t>(sizeof(short)) * totalNbChanP82);

            // Scratch buffers reused across spikes.
            RealignRefineInput refine;
            refine.rawPath       = filPathP82;
            refine.totalSamples  = totalSamplesP82;
            refine.totalNbChan   = totalNbChanP82;
            refine.groupChannels = groupChannelsP82;
            refine.nChan = nChan; refine.nSamp = nSamp; refine.peakSamp0 = peakSamp0; refine.maxShift = maxShift;
            refine.pca = &refineOn; refine.pcaRef = &pcaRef;
            refine.stderiv = isStderivRealign; refine.stderivSeeded = stderivSeeded;
            refine.stderivOrder   = stderivOrder;
            refine.stderivPartner = stderivPartnerPtr;
            refine.stderivSetOff  = stderivSetOffPtr;
            refine.stderivSetMem  = stderivSetMemPtr;
            refine.stderivExpr    = stderivExprPtr;
            refine.clusterTs = &clusterTs;
            refine.measuredCorrected = &notRefined;
            refine.computeStarts = [&]() { timing.setupMs = timing.timer.elapsed(); };
            int nRefined = 0, nClamped = 0;
            realignPcaRefineSearch(filFp82, refine, cumShift, wavBuf, nRefined, nClamped, log, emitFlush);
            fclose(filFp82);
            timing.computeMs = timing.timer.elapsed();

            log << "  PCA-refine: " << nRefined
                << " spike(s) refined";
            if (nClamped > 0)
                log << " (" << nClamped << " skipped — window off edge)";
            log << ".\n";

            // Recompute nShifted from the now-refined cumShift.
            nShifted = 0;
            for (int64_t i = 0; i < N; ++i)
                if (cumShift[static_cast<size_t>(i)] != 0) ++nShifted;
            log << "  total shifted after refine: " << nShifted << "\n";
            emitFlush();
        }
    } else if (pcaRefine && !lagSpace) {                // (realignLagRefineBasis says why itself)
        log << "PCA-projection refine requested but PCA basis not loaded "
               "— skipping.\n";
        emitFlush();
    }

    // -----------------------------------------------------------------------
    // RMS circular group-recenter (opt-in via --recenter-rms)
    //
    // After per-spike alignment, shift the WHOLE cluster by a single offset so
    // its energy envelope sits at peakSamp0.  The anchor is the circular
    // weighted mean of the per-sample RMS² profile (energy across the group,
    // summed over all channels).  The sample axis of the .spk window is
    // periodic, so a circular mean is the correct centroid; it is also exactly
    // invariant to the RMS noise floor — Σ exp(i·2πs/N) over a full period is
    // the sum of the Nth roots of unity, i.e. zero — so a uniform pedestal in
    // the weights cancels with no baseline subtraction.  Weighting by energy
    // (RMS², not RMS) concentrates the mass on the peak.
    //
    // The mean resultant length R (∈[0,1]) guards the degenerate case: when the
    // energy splits into two lobes ~N/2 apart the resultant collapses and the
    // centroid is meaningless.  A clean (bi/tri)phasic spike is a single lobe,
    // so R stays high; if R < rMin we skip the recenter and keep the per-spike
    // alignment rather than throw the cluster to an arbitrary offset.
    //
    // The shift uses the same convention as the per-spike roll
    // (newSpike[t] = oldSpike[(t+δ)%N]; cumShift += δ), so the score stats,
    // mean-after and fresh .fil re-extraction below all pick it up.  Note the
    // circular roll of wavBuf only drives the diagnostics — the .spk content is
    // re-extracted linearly from .fil at clusterTs+cumShift, so the recenter is
    // measured circularly but realised as a clean unwrapped window.
    if (rmsRecenter)
        realignRmsRecenter(wavBuf, cumShift, nShifted, N, nChan, nSamp,
                           spkElems, peakSamp0, rMin, kernel, kernelWidth,
                           log, emitFlush);

    // -----------------------------------------------------------------------
    // Score / shift statistics
    // -----------------------------------------------------------------------
    {
        // Every spike's score against the cluster's mean as it now stands (the passes
        // keep a score only for the spikes they moved), and what the log says of them.
        realign_pass::Options scoreOptions;
        scoreOptions.peakSample  = peakSamp0;
        scoreOptions.topChannels = nTopChan;
        scoreOptions.kernel      = kernel;
        scoreOptions.kernelWidth = kernelWidth;
        scoreOptions.reference   = partReference.empty() ? nullptr : partReference.data();
        std::vector<float> allScores;
        realign_pass::finalScores(wavBuf.data(), N, nChan, nSamp, scoreOptions, allScores);
        const realign_pass::Summary stats = realign_pass::summarize(allScores, cumShift, minScore);
        const float scoreMin = stats.scoreMin, scoreMax = stats.scoreMax, scoreMean = stats.scoreMean;
        const float shiftMean = stats.shiftMeanAbs;
        const int   nBelow = stats.below, shiftMin = stats.shiftMin, shiftMax = stats.shiftMax;

        log << "\n--- Alignment statistics (" << N << " spikes) ---\n";
        if (alignCentroid || alignPeak) {
            // No xcorr ran: no score decided whether a spike moved.
            log << "  no template: every spike aligned on its own waveform\n";
        } else {
            log << "  xcorr score  min=" << QString::number(static_cast<double>(scoreMin), 'f', 3)
                << "  max="              << QString::number(static_cast<double>(scoreMax), 'f', 3)
                << "  mean="             << QString::number(static_cast<double>(scoreMean), 'f', 3)
                << "  (threshold="       << QString::number(static_cast<double>(minScore),  'f', 2) << ")\n";
            log << "  below threshold: " << nBelow << " / " << N
                << " (" << QString::number(100.0 * nBelow / N, 'f', 1) << "%) — left unshifted\n";
        }
        if (nShifted > 0) {
            log << "  shift (samples) min=" << shiftMin
                << "  max=" << shiftMax
                << "  mean-abs=" << QString::number(static_cast<double>(shiftMean), 'f', 2)
                << "  (summed over the passes: maxShift limits each pass)\n";
        }
        log << "\n";
        emitFlush();
    }

    // Where each spike goes: its new time (and phase, in a super-sampled space).
    std::vector<int64_t> newTs, resTs;
    std::vector<int>     oldPhase, newPhase;
    // The session's times, which keep the .res in order (realignNewTimes).
    bool allResOk = false;
    const std::vector<int64_t> allRes = neurofileio::readResAuto(resPath.toLocal8Bit().toStdString(), &allResOk);
    if (!allResOk || static_cast<qint64>(allRes.size()) != static_cast<qint64>(clusteringData->totalNbOfSpikes())) {
        log << "ERROR: could not read the session's times (" << resPath << ") to keep them in order.  Nothing was changed.\n";
        emitFlush();
        return false;
    }
    realignNewTimes(clusterTs, cumShift, allRes, gidx, upFactor, phaseCol, clusteringData,
                    newTs, resTs, oldPhase, newPhase, log, emitFlush);
    nShifted = 0;                                    // (less the spikes left where they were)
    for (const int sh : cumShift) if (sh != 0) ++nShifted;

    // -----------------------------------------------------------------------
    // Project waveform onto per-channel PCA basis → full .fet row (timeDim values)
    // Row layout: [pca_ch0_pc0, pca_ch0_pc1, ..., pca_chN_pcK, extras..., timestamp]
    // -----------------------------------------------------------------------
    const auto makeFetRow = [&](int64_t csIdx, const int16_t* wav, int64_t ts) {
        return realignFeatureRow(pca, nChan, nSamp, timeDim, nFeatCols, nPcaFeats, nExtraFeats,
                                 extraFeats, gidx, clusteringData, csIdx, wav, ts);
    };

    // -----------------------------------------------------------------------
    // Open raw signal file for re-extraction from .fil/.dat
    // (still needed to fill wavBuf with real signal at corrected timestamps)
    // -----------------------------------------------------------------------
    const int totalNbChan = clusteringData->getTotalNbChannels();
    const QList<int>& groupChannels = clusteringData->getCurrentChannels();

    const QString& filPath = rawPath;
    timing.wprepMs = timing.timer.elapsed();
    FILE* filF = fopen(filPath.toLocal8Bit().constData(), "rb");
    if (!filF) {
        log << "ERROR: cannot open raw file " << filPath
            << " to re-cut the moved windows.  Nothing was changed.\n";
        emitFlush();
        return false;
    }

    const int64_t totalSamples =
        static_cast<int64_t>(QFileInfo(filPath).size())
        / (static_cast<int64_t>(sizeof(short)) * totalNbChan);

    // The kernel spec for a super-sampled re-cut: the recording's geometry, this
    // space's factor, the .spk's transform (same operator and seed as above).
    std::vector<int> upChans(groupChannels.begin(), groupChannels.end());
    neurosuite::core::SpikeWindowSpec upCut;
    upCut.nSamp = d.baseNbSamplesPerWaveform(); upCut.peakSample = d.basePeakSampleIndex() - 1;
    upCut.totalNbChannels = totalNbChan; upCut.groupChannels = upChans.data(); upCut.nChan = nChan;
    upCut.supersample = upFactor;
    upCut.interp = supersampleInterpFor(ws.spkWork, featureMethod(ws.spkWork), upFactor);   // the file's own interpolator
    upCut.applyTransform = spkIsTransformed; upCut.order = stderivOrder;
    upCut.partner = stderivPartnerPtr; upCut.setOff = stderivSetOffPtr; upCut.setMem = stderivSetMemPtr; upCut.expr = stderivExprPtr;
    upCut.seedFromPrevious = stderivSeeded;
    RealignCut cut;
    cut.fil = filF; cut.path = filPath; cut.totalSamples = totalSamples;
    cut.totalNbChan = totalNbChan; cut.groupChannels = groupChannels;
    cut.nChan = nChan; cut.nSamp = nSamp; cut.peakSamp0 = peakSamp0;
    cut.basePeak0 = d.basePeakSampleIndex() - 1; cut.upFactor = upFactor;
    cut.upCut = upCut;
    cut.spkIsTransformed = spkIsTransformed; cut.stderivSeeded = stderivSeeded;
    cut.stderivOrder = stderivOrder;
    cut.stderivPartner = stderivPartnerPtr; cut.stderivSetOff = stderivSetOffPtr;
    cut.stderivSetMem = stderivSetMemPtr; cut.stderivExpr = stderivExprPtr;
    cut.ext = extRecords.get();
    if (!extRecords) {
        const QString spkMethod = featureMethod(ws.spkCommitted);
        const QString spkx = spkxPathFor(spkMethod);
        const neurosuite::custody::Anchor own = neurosuite::custody::parseAnchor(QFileInfo(ws.spkCommitted).fileName().toStdString());
        QString why;
        if (QFileInfo::exists(spkx + QStringLiteral(".stalebkp")))
            why = QStringLiteral("its extended records were set aside (%1.stalebkp: the rows were\n"
                                 "  renumbered, by a dedup)").arg(QFileInfo(spkx).fileName());
        else if (QFileInfo::exists(spkx))
            why = QStringLiteral("%1 is not of these rows (another spike count or geometry)").arg(QFileInfo(spkx).fileName());
        else if (own.ok && !own.suffix.empty())
            why = QStringLiteral("the stage holds rows of its own and has no %1").arg(QFileInfo(spkx).fileName());
        if (!why.isEmpty())
            cut.extendedHint = QStringLiteral(
                "  If this stage was made by Add Residual Spikes, its rows of residual spikes are not\n"
                "  windows of the recording and are checked against their extended records -- but\n"
                "  %1.  Rebuild them first: Clusters > Rebuild Residual Spikes'\n"
                "  Extended Records (then realign again).  Otherwise:\n").arg(why);
    }

    // -----------------------------------------------------------------------
    // Write realignment results directly into the persistent .pending files.
    // These were seeded from the originals on document open (and re-seeded
    // after every save/reject), so they are always complete files ready for
    // random-access writes.  The originals remain untouched until save.
    // -----------------------------------------------------------------------
    FILE* spkW = fopen(ws.spkWork.toLocal8Bit().constData(), "r+b");
    FILE* resW = fopen(pendingResPath.toLocal8Bit().constData(), "r+b");
    FILE* fetW = fopen(ws.fetWork.toLocal8Bit().constData(), "r+b");
    if (!spkW || !resW || !fetW) {
        if (spkW) fclose(spkW);
        if (resW) fclose(resW);
        if (fetW) fclose(fetW);
        if (filF) fclose(filF);
        log << "ERROR: cannot open pending files for writing\n";
        return false;
    }

    PendingRealign pending;
    pending.method         = ws.method;
    pending.clusterId      = clusterId;
    pending.onChildLayer   = (childData != nullptr && &data() == childData);
    pending.logIdx         = logActionOpen ? lastLoggedActionIdx : -1;
    pending.nChan          = nChan;
    pending.nSamp          = nSamp;
    pending.bytesPerSpike  = bytesPerSpike;
    pending.spkElems       = spkElems;
    pending.timeDim        = timeDim;
    pending.nFeatCols      = nFeatCols;
    pending.records.reserve(static_cast<size_t>(N));

    // The stored rows must be the windows at their .res in this recording: every moved
    // spike is re-cut from it and every other keeps its stored row.  (realignVerifyStoredRows)
    if (!realignVerifyStoredRows(cut, gidx, storedWav, resTs, oldPhase, log, emitFlush)) {
        if (spkW) fclose(spkW);
        if (resW) fclose(resW);
        if (fetW) fclose(fetW);
        fclose(filF);
        return false;
    }

    timing.wopenMs = timing.timer.elapsed();
    //The overlay batch (epoch-snapshot step 7): every record written into the
    //pending file below is also staged here and published afterwards, so
    //snapshots from then on serve these bytes from memory while epochs
    //pinned before this batch never see them.
    QHash<qint64, std::shared_ptr<const QByteArray>> overlayBatch;
    const int64_t notRecut = realignPlanRows(cut, clusteringData, gidx, storedWav, resTs, oldPhase,
                                             timeDim, nFeatCols, phaseCol, makeFetRow,
                                             wavBuf, cumShift, newTs, newPhase, pending.records);

    // ── Application ───────────────────────────────────────────────────────
    // Up to here no file and no table was changed: the files were read and the
    // rows computed (pending.records).
    realignApplyRows(pending.records, /*forward*/ true, bytesPerSpike, timeDim, nFeatCols,
                     spkW, resW, fetW, clusteringData, childData, overlayBatch);

    fclose(spkW);
    fclose(resW);
    fclose(fetW);
    SpkMemoryCache::instance().markWritten(ws.spkWork);   // rows rewritten in place
    fclose(filF);
    if (notRecut > 0) {
        nShifted = 0;
        for (int64_t i = 0; i < N; ++i)
            if (cumShift[static_cast<size_t>(i)] != 0) ++nShifted;
        log << "WARNING: " << notRecut << " spike(s) could not be re-cut from " << filPath
            << " at their new time (window outside the file or a read error);\n"
            << "  they were left unmoved.\n";
        emitFlush();
    }
    timing.wwriteMs = timing.timer.elapsed();

    // spkFileName already points to pendingSpkPath (set on open and kept
    // permanently) — no redirect needed here.
    {
        const auto batch = std::make_shared<const PendingRealign>(std::move(pending));
        pendingRealign.push_back(batch);
        realignsToRecord.push_back(batch);       // an undo step once the job is over (recordRealignUndo)
    }
    {
        // Rows whose time changed, for followMovedSpikes; recorded before the
        // generation bump, which marks the times they moved from.
        std::vector<int64_t> moved;
        for (int64_t i = 0; i < N; ++i)
            if (cumShift[static_cast<size_t>(i)] != 0) moved.push_back(gidx[static_cast<size_t>(i)]);
        recordMovedRows(moved);
    }
    ++spikeTimesGeneration;          // synced feature spaces are now stale
    // ... except the one just written: its working copy IS the new times.
    if (!ws.isOrigin) syncedGeneration.insert(ws.fetCommitted, spikeTimesGeneration.load());

    //Publish the overlay batch (revertible: Data::revertLastSpkOverlayBatch pops it).
    //Both Data layers read the same pending .spk, so both get the batch —
    //the records are shared, not copied.
    clusteringData->applySpkOverlayBatch(overlayBatch, /*revertible*/ true);
    if (childData) childData->applySpkOverlayBatch(overlayBatch, /*revertible*/ true);

    log << "Done. " << nShifted << " shifted. (pending save)\n";

    // Capture after-mean for the review dialog.
    if (meanAfter) realignMeanInto(wavBuf, N, spkElems, *meanAfter);

    // What the realign did: the snapshots show the cluster before and after, not how
    // many spikes moved or how far.
    if (curationLogger && curationLogger->isOpen() && logActionOpen)
        realignRecordDetails(curationLogger.get(), cumShift, nShifted, notRecut);

    // Log the cluster after realignment — features and timestamps have been
    // updated.  Served from the batch centroid cache during Align-All.
    // Not undoable: the realign rewrites features/waveforms in place and
    // pushes NO Data-undo entry, so the ring must not pair it with one.
    logAfterNotUndoable(QList<int>{ clusterId });
    realignLogClose.committed = true;

    if (timing.on) realignLogTiming(timing, clusterId, N, log, emitFlush);
    // Record this call's end so the next cluster can report its gap.  Updated
    // unconditionally (cheap) so it is correct regardless of the timing flag.
    realignPrevEndMs = static_cast<long long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());

    return true;
}

// ---------------------------------------------------------------------------
// Undo and redo of a realign.
//
// A realign leaves a record of every row it rewrote (PendingRealign: the time,
// the feature row and the waveform row, as they were and as it left them).  When
// the job is over the record becomes a step of the undo history
// (recordRealignUndo); Undo writes the rows as they were and Redo as the realign
// left them, both through realignApplyRows, the function the realign itself
// writes with.  The other feature spaces follow the moved spikes as they do
// after a realign.
//
// What it relies on: the rows in the files are the ones the record expects.  The
// history's order gives that for realigns and edits; a nudge rewrites rows
// without a record, so it drops the realign steps (dropRealignUndo).
// ---------------------------------------------------------------------------
bool KlustersDoc::applyRealignBatch(const PendingRealign& batch, bool forward, QString* error)
{
    const auto fail = [&](const QString& why) { if (error) *error = why; return false; };
    if (!clusteringData) return fail(tr("No document is open."));
    if (batch.method != activeMethod)
        return fail(tr("This realign ran in the %1 feature space: show that space to %2 it.")
                        .arg(batch.method.isEmpty() ? tr("untagged") : batch.method,
                             forward ? tr("redo") : tr("undo")));
    QString wsErr;
    // A space other than the .clu's own: its working copies in place and loaded, as before a realign.
    if (!prepareShownSpaceForRealign(&wsErr)) return fail(wsErr);
    const SpaceFiles ws = workingSetOf(activeMethod, &wsErr, /*seed*/ false);
    if (!ws.valid) return fail(tr("The %1 space has no working copies to write (%2).").arg(activeMethod, wsErr));
    if (!ws.isOrigin && (activeSpkPath != ws.spkWork || activeFetPath != ws.fetWork))
        return fail(tr("The %1 space is shown from its saved files, not its working copies.").arg(activeMethod));
    const Data& d = data();
    if (d.nbOfChannels() != batch.nChan || d.nbSamplesPerWaveform() != batch.nSamp
        || d.timeDimension() != batch.timeDim)
        return fail(tr("The %1 space no longer has the shape this realign was done in.").arg(activeMethod));

    FILE* spkW = fopen(ws.spkWork.toLocal8Bit().constData(), "r+b");
    FILE* resW = fopen(pendingResPath.toLocal8Bit().constData(), "r+b");
    FILE* fetW = fopen(ws.fetWork.toLocal8Bit().constData(), "r+b");
    if (!spkW || !resW || !fetW) {
        if (spkW) fclose(spkW);
        if (resW) fclose(resW);
        if (fetW) fclose(fetW);
        return fail(tr("Cannot open the working files of the %1 space for writing.").arg(activeMethod));
    }

    // No view computation may read rows half written.
    for (int i = 0; i < viewList->count(); ++i) viewList->at(i)->supersedeAllViewThreads();

    QHash<qint64, std::shared_ptr<const QByteArray>> overlayBatch;
    realignApplyRows(batch.records, forward, batch.bytesPerSpike, batch.timeDim, batch.nFeatCols,
                     spkW, resW, fetW, clusteringData, childData, overlayBatch);
    fclose(spkW);
    fclose(resW);
    fclose(fetW);
    SpkMemoryCache::instance().markWritten(ws.spkWork);

    // The spikes whose time changed: the other spaces follow them, as after the realign.
    std::vector<int64_t> moved;
    for (const PendingSpkRecord& r : batch.records)
        if (r.ts != r.origTs) moved.push_back(r.destPos);
    recordMovedRows(moved);
    ++spikeTimesGeneration;
    if (!ws.isOrigin) syncedGeneration.insert(ws.fetCommitted, spikeTimesGeneration.load());

    clusteringData->applySpkOverlayBatch(overlayBatch, /*revertible*/ false);
    if (childData) childData->applySpkOverlayBatch(overlayBatch, /*revertible*/ false);
    modified = true;

    // What the application does when a realign job ends (applyRealignResult).
    const int id = batch.clusterId;
    const int parent_ = batch.onChildLayer ? parentOfChild(id) : id;
    if (parent_ >= 0) refeaturizeRealignedClusters(QList<int>{ parent_ });   // 0: the noise cluster (realigned per spike)
    invalidateWaveformCache(id);
    invalidateCorrelogramCache(id);
    collisionRowsMoved();                    // rebuilt once, when the undo or redo has ended (the idle poll), or followed
    forceClusterRefresh(id);
    notifyClusterFeaturesReprojected(id);
    if (batch.onChildLayer && parent_ > 0) notifyClusterFeaturesReprojected(parent_);
    emit realignStepApplied();
    return true;
}

void KlustersDoc::logRealignUndoRedo(const PendingRealign& batch, bool redo)
{
    if (!curationLogger || !curationLogger->isOpen())
        return;
    qlonglong moved = 0;
    for (const PendingSpkRecord& r : batch.records) moved += (r.ts != r.origTs);
    curationLogger->beginAction(redo ? CurationLogger::ActionType::REDO : CurationLogger::ActionType::UNDO,
                                QList<ClusterSnapshot>());
    curationLogger->recordActionDetails({
        { QStringLiteral("edit"),    QStringLiteral("realign") },
        { QStringLiteral("layer"),   batch.onChildLayer ? QStringLiteral("child") : QStringLiteral("parent") },
        { QStringLiteral("cluster"), batch.clusterId },
        { QStringLiteral("n_rows"),  static_cast<qlonglong>(batch.records.size()) },
        { QStringLiteral("n_moved"), moved },
        { QStringLiteral("reverts_action_idx"), batch.logIdx },
    });
    curationLogger->markCurrentActionNotUndoable();
    curationLogger->setUndone(batch.logIdx, !redo);
}

int KlustersDoc::recordRealignUndo(bool joinPrevious)
{
    std::vector<std::shared_ptr<const PendingRealign>> batches;
    batches.swap(realignsToRecord);
    if (batches.empty()) return 0;
    if (joinPrevious) undoHistory.joinNext();
    const bool several = batches.size() > 1;
    if (several && !joinPrevious) undoHistory.beginGroup();
    for (const std::shared_ptr<const PendingRealign>& b : batches) {
        UndoEntry u;
        u.realign = b;
        // The rows kept: the time and feature rows twice, the old waveform row where it
        // is not also the new one (that one the overlay holds anyway until a save, and
        // this entry after it).
        qint64 cost = 0;
        for (const PendingSpkRecord& r : b->records)
            cost += static_cast<qint64>(2 * sizeof(int64_t)) * b->timeDim
                  + (r.origSpk == r.spk ? 1 : 2) * b->bytesPerSpike;
        u.cost = cost;
        if (joinPrevious) undoHistory.joinNext();      // each joins the step before it
        pushUndoEntry(u);
    }
    if (several && !joinPrevious) undoHistory.endGroup();
    qint64 mine = 0;
    for (const std::shared_ptr<const PendingRealign>& b : batches)
        for (const PendingSpkRecord& r : b->records)
            mine += static_cast<qint64>(2 * sizeof(int64_t)) * b->timeDim
                  + (r.origSpk == r.spk ? 1 : 2) * b->bytesPerSpike;
    // Preferences > Session > Undo: what the kept rows may take together.
    const qint64 budget = static_cast<qint64>(configuration().getRealignUndoMemoryMB()) << 20;
    while (undoHistory.totalCost() > budget && undoHistory.dropOldestCostly()) {}
    if (mine > budget)
        emit undoRefused(budget == 0
            ? tr("Realigns are not kept for undo (Preferences: memory for the undo of realigns is 0).")
            : tr("This realign rewrote %1 MB of rows, more than is kept for an undo (%2 MB, in the Preferences): "
                 "it cannot be undone.  Close without saving to go back.")
                  .arg(qMax<qint64>(1, mine >> 20)).arg(budget >> 20));
    refreshUndoRedoEnable();
    return static_cast<int>(batches.size());
}

void KlustersDoc::dropRealignUndo()
{
    realignsToRecord.clear();
    if (undoHistory.removeRealignEntries() > 0) {
        Data::setUndoLevelsNeeded(undoHistory.parentLevels() + 1);
        refreshUndoRedoEnable();
    }
}

void KlustersDoc::invalidateWaveformCache(int clusterId)
{
    clusteringData->invalidateWaveformCache(clusterId);
    // Keep the child layer in step so child views re-read the realigned .spk instead
    // of serving stale cached waveforms.  A parent-parent realign touches that parent's children;
    // a child realign (child scope) touches the child itself and its parent.
    if (childData) {
        childData->invalidateWaveformCache(clusterId);
        for (int kid : childrenOf(QList<int>{ clusterId }))
            childData->invalidateWaveformCache(kid);
        const auto it = childToParent.constFind(clusterId);
        if (it != childToParent.constEnd())
            clusteringData->invalidateWaveformCache(it.value());
    }
}

void KlustersDoc::refeaturizeRealignedClusters(const QList<int>& parents)
{
    if (parents.isEmpty())
        return;
    // ONE extrema pass at the END of the mutation cycle, not one per mutating
    // function: the realign commits ran per cluster on the worker thread and
    // rewrote feature rows without touching the extrema, so until this runs
    // the stored bounds predate the batch and the views' world refresh
    // (clusterFeaturesReprojected -> recomputeWorldBounds) reads yesterday's
    // envelope -- realigned points beyond it drew clipped.  featureValuesChanged
    // makes skipped dimensions scan the listed clusters and widen (grow), and
    // refuses the skip where a listed cluster's row gave the extremum (shrink).
    clusteringData->minMaxDimensionCalculation(parents,
                                               /*featureValuesChanged=*/ true);

    if (childData) {
        // The commit mirrored the rows into the child layer (second Data over
        // the same spikes), so its extrema are equally stale.  Translate the
        // parents to their children; an empty translation degrades to the empty
        // list, which is the established unconditional-full-rescan request.
        QList<int> children;
        for (int p : parents)
            for (int c : parentToChildren.value(p))
                if (!children.contains(c))
                    children.append(c);
        childData->minMaxDimensionCalculation(children,
                                              /*featureValuesChanged=*/ true);
    }
}

void KlustersDoc::notifyClusterFeaturesReprojected(int clusterId)
{
    // Thin main-thread emitter for realign.  Nudge emits clusterFeaturesReprojected
    // directly (it runs on the GUI thread), but realignSpikes — and its in-place
    // updateFeatureRow commit — runs on the realign worker thread.  Emitting there
    // would queue the slot, which could then land AFTER the post-realign matrix
    // update it must precede.  Realign's completion handlers run on the GUI thread
    // once the worker has finished committing, so they call this to raise the
    // signal synchronously and in order.
    emit clusterFeaturesReprojected(clusterId);
}

void KlustersDoc::invalidateCorrelogramCache(int clusterId)
{
    clusteringData->invalidateCorrelogramCache(clusterId);
}

// ---------------------------------------------------------------------------
// Persistent pending files: init on open, commit+renew on save, reseed on reject
// ---------------------------------------------------------------------------

bool KlustersDoc::initPendingFiles()
{
    // Build the four pending paths from the current originals.
    pendingSpkPath = origSpkPath + QStringLiteral(".pending");
    pendingResPath = origResPath + QStringLiteral(".pending");
    pendingFetPath = origFetPath + QStringLiteral(".pending");
    pendingCluPath = docUrl       + QStringLiteral(".pending");

    // Helper: overwrite dst with a fresh copy of src.
    auto seedFile = [](const QString& src, const QString& dst) -> bool {
        QFile::remove(dst);
        if (!QFile::copy(src, dst)) {
            qWarning() << "[initPendingFiles] copy failed:" << src << "->" << dst;
            QFile::remove(dst);          // a failed copy can leave a partial file behind
            return false;
        }
        // A partial seed must never survive: the save checks only that the pending file
        // EXISTS, so a truncated one would later be copied straight over a good original.
        if (QFileInfo(src).size() != QFileInfo(dst).size()) {
            qWarning() << "[initPendingFiles] incomplete copy (" << QFileInfo(dst).size() << "of"
                       << QFileInfo(src).size() << "bytes):" << src << "->" << dst;
            QFile::remove(dst);
            return false;
        }
        return true;
    };

    const bool ok = seedFile(origSpkPath, pendingSpkPath)
                 && seedFile(origResPath, pendingResPath)
                 && seedFile(origFetPath, pendingFetPath)
                 && seedFile(docUrl,        pendingCluPath);

    if (ok) {
        // Each copy equals its original right now; the save skips what stays so.
        for (const QString& w : {pendingSpkPath, pendingResPath, pendingFetPath}) {
            const QString o = w.left(w.size() - int(QStringLiteral(".pending").size()));
            syncStamps[w] = filecommit::markInSync(QFile::encodeName(w).toStdString(),
                                                   QFile::encodeName(o).toStdString());
        }
        // Redirect the waveform reader and clu writer to the pending files.
        // They will remain here for the entire document session.
        clusteringData->setSpkFileName(pendingSpkPath);
        // The child layer reads the SAME spikes; point its waveform reader at the same
        // pending .spk so child views show the realigned waveforms.  Without this the parent
        // reads pending (aligned) while children keep reading the original (shifted/scattered).
        if (childData) childData->setSpkFileName(pendingSpkPath);
        tmpCluFile = pendingCluPath;
        // With the .clu's own space shown (always so for a late seed: realign
        // and nudge are refused in another space), what is loaded is now these
        // copies; switchFeatureSpace holds and restores the space by them.
        if (activeMethod == originMethod) {
            activeFetPath = pendingFetPath;
            activeSpkPath = pendingSpkPath;
        }
    } else {
        // Leave NO half-state.  The four paths are assigned above, BEFORE the copies, so on failure
        // they pointed at files that were never seeded: saveDocument would still target
        // pendingCluPath, the save would try to commit files that do not exist (a
        // spurious "save failed" on a save that in fact worked), and the lazy retry guard
        // `if (pendingResPath.isEmpty())` could never fire.  Clear them instead: the session then
        // runs in plain non-pending mode -- tmpCluFile still names the real .clu, saveDocument writes
        // there directly, stagePendingFiles no-ops -- and the next realign retries the seed.
        //
        // The copies that DID succeed are removed too: nothing points at them
        // any more, so they would only linger beside the originals.  The usual
        // case is a session opened from its .fet before any .clu exists -- the
        // .clu seed fails after the .spk/.res/.fet seeds were written.
        for (const QString& p : {pendingSpkPath, pendingResPath, pendingFetPath, pendingCluPath})
            QFile::remove(p);
        pendingSpkPath.clear(); pendingResPath.clear();
        pendingFetPath.clear(); pendingCluPath.clear();
    }
    return ok;
}

void KlustersDoc::removePendingFiles()
{
    // Scratch only: Save commits their contents to the originals, and a session closed without saving
    // has deliberately discarded them.  Nothing reads them across sessions -- initPendingFiles()
    // re-seeds unconditionally, so a leftover set is never trusted, only overwritten.  Removing them
    // here keeps a closed session from leaving a second full copy of spk/res/fet/clu on disk (~459 MB
    // per 8-channel group here, for every group ever opened).
    for (const QString& p : { pendingSpkPath, pendingResPath, pendingFetPath, pendingCluPath })
        if (!p.isEmpty()) QFile::remove(p);
    discardSyncedFeatureSpaces();   // other spaces' synced working copies
    pendingSpkPath.clear(); pendingResPath.clear();
    pendingFetPath.clear(); pendingCluPath.clear();
}


bool KlustersDoc::stagePendingFiles(const QString& spkTarget, const QString& resTarget,
                                    const QString& fetTarget, std::vector<std::string>& targets,
                                    bool& waveforms, QString* error)
{
    waveforms = false;
    // No pending set (the seed failed and initPendingFiles cleared the paths): the
    // session reads the originals directly and there is no working copy to commit.
    if (pendingCluPath.isEmpty()) return true;

    struct Pair2 { QString work, target; QString label; bool waveform; };
    QList<Pair2> pairs = {
        {pendingSpkPath, spkTarget, QStringLiteral("spk"), true},
        {pendingResPath, resTarget, QStringLiteral("res"), true},
        {pendingFetPath, fetTarget, QStringLiteral("fet"), true},
    };
    // Other feature spaces synced this session (syncFeatureSpace): committed in
    // the same transaction; they stay live, like the .clu space's.
    for (auto it = syncedPending.constBegin(); it != syncedPending.constEnd(); ++it)
        pairs.append({it.value(), it.key(), QStringLiteral("synced feature space"), false});

    for (const Pair2& p : pairs) {
        if (p.work.isEmpty()) continue;
        if (!QFile::exists(p.work)) {
            *error = QString("Cannot commit %1 — pending file missing:\n%2").arg(p.label, p.work);
            return false;
        }
        // Every working copy is size-invariant for a session (realign rewrites
        // rows in place), so one whose size differs from the file it would replace
        // is truncated -- or, on Save As, the target is another recording.
        // Refuse rather than clobber a good file with it.
        if (QFile::exists(p.target) && QFileInfo(p.work).size() != QFileInfo(p.target).size()) {
            *error = QString("Cannot commit %1 — the pending file is %2 bytes but the file it "
                             "would replace is %3.\nThe pending copy looks incomplete, so nothing "
                             "was overwritten:\n%4\n→ %5")
                         .arg(p.label).arg(QFileInfo(p.work).size()).arg(QFileInfo(p.target).size())
                         .arg(p.work, p.target);
            return false;
        }
        const std::string work = QFile::encodeName(p.work).toStdString();
        const std::string target = QFile::encodeName(p.target).toStdString();
        // At parity (nothing realigned, nudged or synced since the last save):
        // nothing to write.  Proven from the stamps alone in the common case.
        if (filecommit::atParity(work, target, syncStamps[p.work])) continue;
        std::string e;
        if (!filecommit::stageCopy(work, target, &e)) {
            *error = QString("Cannot commit %1:\n%2").arg(p.label, QString::fromStdString(e));
            return false;
        }
        targets.push_back(target);
        if (p.waveform) waveforms = true;
    }
    return true;
}

void KlustersDoc::renewPendingAfterCommit(bool waveformsCommitted)
{
    if (pendingCluPath.isEmpty()) { pendingRealign.clear(); return; }

    // Every realign batch is on disk now (committed, or already at parity).
    // Don't replay them.
    const bool hadRealign = !pendingRealign.empty();
    pendingRealign.clear();
    //And the overlay with it (epoch-snapshot step 7): the pending file the
    //readers fall through to holds the same bytes.  A reader holds the file in
    //memory as it was when installed (SpkMemoryCache), so reinstall it first --
    //the file is read once, and the overlay it still sees holds the same bytes --
    //then drop the overlay, so no published snapshot ever pairs the old bytes
    //with an empty overlay.  Only when waveforms actually moved: reinstalling
    //rereads the whole .spk.
    if (waveformsCommitted || hadRealign) {
        if (clusteringData) { clusteringData->reopenSpkReader(); clusteringData->clearSpkOverlay(); }
        if (childData)      { childData->reopenSpkReader();      childData->clearSpkOverlay(); }
    }

    // Save As repointed origSpkPath/origResPath/origFetPath and docUrl at a NEW
    // location, so the pending files next to the old one are orphans and a fresh
    // set is derived there (initPendingFiles stamps it).
    const bool pathsMoved =
           pendingSpkPath != origSpkPath + QStringLiteral(".pending")
        || pendingResPath != origResPath + QStringLiteral(".pending")
        || pendingFetPath != origFetPath + QStringLiteral(".pending")
        || pendingCluPath != docUrl      + QStringLiteral(".pending");
    if (pathsMoved) {
        for (const QString& stale : { pendingSpkPath, pendingResPath, pendingFetPath, pendingCluPath })
            if (!stale.isEmpty()) QFile::remove(stale);
        initPendingFiles();
    } else {
        // Each working copy now equals its file: record it, so the next save
        // need not read either to know.
        const QList<QPair<QString, QString>> pairs = {
            {pendingSpkPath, origSpkPath}, {pendingResPath, origResPath}, {pendingFetPath, origFetPath}};
        for (const auto& pr : pairs)
            syncStamps[pr.first] = filecommit::markInSync(QFile::encodeName(pr.first).toStdString(),
                                                          QFile::encodeName(pr.second).toStdString());
        for (auto it = syncedPending.constBegin(); it != syncedPending.constEnd(); ++it)
            syncStamps[it.value()] = filecommit::markInSync(QFile::encodeName(it.value()).toStdString(),
                                                            QFile::encodeName(it.key()).toStdString());
    }

    // Localisation probe (Data::checkSpikeFeatureInvariant): realignSpikes updated the
    // in-memory feature rows in place (updateFeatureRow) before this commit.  If it
    // left a feature-row/spike-count mismatch, this names the realign at its boundary
    // instead of letting it surface later in a curation-log snapshot.
    if (clusteringData) clusteringData->checkSpikeFeatureInvariant("realign-commit/parent");
    if (childData)      childData->checkSpikeFeatureInvariant("realign-commit/child");
}

// ---------------------------------------------------------------------------
// KlustersDoc::clusterHasMembers
// ---------------------------------------------------------------------------
// Returns true iff `clusterId` is present in Data::clusterInfoMap with
// nbSpikes() > 0.  This is the same map createFeatureFile() reads when
// building the recluster temp .fet, so a false return here will produce
// an empty .fet → KK aborts with the cryptic "Array::SetSize: n < 1
// (n=0, tag=Data (nPoints*nDims))" once it tries to allocate.
//
// The cluster palette reads its membership counts from spikesByCluster
// (a row → cluster table) which can stay populated even when
// clusterInfoMap loses the corresponding key — typically after a
// curation-log replay, an undone merge/split, or an aborted reorder
// where the row-table commit landed but the clusterInfoMap rebuild
// didn't fire.  (Note: nudge itself does NOT desync the map — it only
// mutates feature rows and timestamps.  If recluster fails right after
// a nudge, the desync was already present BEFORE the nudge.)  Catching
// the desync here turns a downstream KK exception into a useful UI
// message and lets the user save / reopen to resync.
// ---------------------------------------------------------------------------
bool KlustersDoc::clusterHasMembers(int clusterId) const
{
    if (!clusteringData) return false;
    return clusteringData->clusterHasMembers(clusterId);
}

bool KlustersDoc::activeClusterHasMembers(int clusterId) const
{
    // data() == childData in hierarchical mode, clusteringData otherwise, so a
    // child id is validated against the clustering that actually owns it.
    return data().clusterHasMembers(clusterId);
}

void KlustersDoc::resyncActiveClusterInfoMap()
{
    // Repair a row-table/cluster-map desync on the active clustering (the same
    // one activeClusterHasMembers validates against) without a save+reopen.
    //
    // The resync builds FRESH tables and swaps them in (it has not rebuilt
    // the map in place since the snapshot conversion), so this is a
    // membership-only change: supersede the in-flight jobs without waiting
    // (epoch-snapshot step 6b), same as the edit/renumber paths.
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();

    data().resyncClusterInfoMapFromRowTable();
}

// ---------------------------------------------------------------------------
// KlustersDoc::nudgeClusterTimestamps
// ---------------------------------------------------------------------------
// Shift every spike in @p clusterId by @p deltaSamples raw samples.
// Re-extracts waveforms from .fil at the new timestamp and reprojects onto
// the .pca.N eigenvectors, applying the spatial+temporal derivative if the
// PCA model has nCh == nChan - 1 (stderiv pipeline detection).
// ---------------------------------------------------------------------------
bool KlustersDoc::nudgeClusterTimestamps(int clusterId, int deltaSamples)
{
    if (!clusteringData) return false;
    if (deltaSamples == 0) return true;
    // Like realign, the nudge runs IN THE SHOWN SPACE: it rewrites that space's
    // .spk/.fet working copies and the shared .res; every other space follows.
    // (A _D lag space too: its basis is an ordinary PCAE basis on a widened window.)
    QString wsErr;
    const SpaceFiles ws = workingSetOf(activeMethod, &wsErr, /*seed*/ false);
    auto refuse = [&](const QString& why) {
        if (auto* sb = app() ? app()->statusBar() : nullptr) sb->showMessage(why, 6000);
        qWarning().noquote() << "[nudge]" << why;
        return false;
    };
    if (!ws.valid) return refuse(tr("Nudge: the %1 space has no working copies to write (%2).").arg(activeMethod, wsErr));
    for (const FeatureSpace& s : availableFeatureSpaces())
        if (s.method == activeMethod && s.method != originMethod && !s.projection)
            return refuse(tr("Nudge does not run in the %1 space: its features are not a projection of waveforms (no basis); show a waveform space first.").arg(activeMethod));
    if (!ws.isOrigin && (activeSpkPath != ws.spkWork || activeFetPath != ws.fetWork))
        return refuse(tr("Nudge: the %1 space is shown from its saved files, not its working copies.").arg(activeMethod));

    logBefore(CurationLogger::ActionType::NUDGE, QList<int>{ clusterId });

    // ── Supersede in-flight view jobs, without waiting (epoch-snapshot
    // step 7 — the LAST blocking quiesce goes).  The bytes this nudge
    // rewrites reach readers epoch-correctly through the SpkOverlay: jobs
    // launched after the batch's publish read the new records from memory,
    // and epochs pinned before it keep their own.  What the old wait still
    // covered is now the accepted delta: a job superseded here can, before
    // its next cancellation check, read a base-file record mid-rewrite or
    // an in-memory .fet row mid-update — torn VALUES inside a result the
    // generation guard then discards, never a memory hazard (record reads
    // fill fixed-size buffers; every feature consumer clamps or treats the
    // value as data).  The big realign worker has always run its writes
    // under exactly this contract — it never quiesced the views — so the
    // nudge now simply states the same one.
    for (int i = 0; i < viewList->count(); ++i)
        viewList->at(i)->supersedeAllViewThreads();

    if (pendingResPath.isEmpty()) {
        if (!initPendingFiles()) return false;
    }

    Data& d              = *clusteringData;
    const int   nChan    = d.nbOfChannels();
    const int   nSamp    = d.nbSamplesPerWaveform();
    // A super-sampled space: a nudge of one SAMPLE keeps each spike's phase; the
    // window is re-cut through the extraction kernel at the new sample and that
    // phase (the .fet's last feature column).
    const int   upFactor = d.supersampleFactor();
    const int   phaseCol = supersamplePhaseColumn();
    const int   peakSamp0 = d.peakSampleIndex() - 1;  // 0-based
    const int   timeDim  = d.timeDimension();
    const int   nFeatCols = timeDim - 1;
    const int   totalNbChan = d.getTotalNbChannels();
    const QList<int>& groupChannels = d.getCurrentChannels();

    // ── Load .pca.N / .pcaD.N model ──────────────────────────────────────
    // .pcaD.N is written by process_pca when its output is .fetD.N.
    // Its existence definitively identifies a stderiv session — no need
    // for the nCh==nChan-1 heuristic.  Loaded below through the PCAE loader
    // (neurosuite::core::loadPca), which validates the header and carries the
    // transform Method the reprojection reads.  PcaBasis is the core type
    // (KlustersDoc alias in klustersdoc.h); a local redefinition here used to
    // shadow it, leaving pca with no `method` field and the wrong type for
    // loadPca's reference parameter.
    PcaBasis pca;

    // Pipeline detection — two independent signals.  Decoupling them fixes
    // Pipeline C (raw .spk + stderiv .fetD/.pcaD) which was previously
    // misclassified as a raw session because only the .spk variant was
    // checked: PCA basis selection would fall back to .pca.N and feature
    // reprojection would skip the stderiv transform, silently corrupting
    // .fetD rows written by nudge.
    //
    //   spkIsTransformed — .spk stores stderiv waveforms (Pipeline D).
    //                      Apply applyStderivTransform when writing the
    //                      re-extracted raw waveform back to .spk; for
    //                      raw .spk (Pipeline A, C) write it unchanged.
    //                      Do NOT infer this from .pcaD existence — if
    //                      the session was opened with raw .spk.N and
    //                      ndm_pca_stderiv ran later producing .pcaD.N,
    //                      applying the transform to already-raw waveforms
    //                      would double-transform them.
    //   fetIsStderiv    — .fet features are stderiv-space, built on the
    //                      stderiv .pca basis.  Select .pca.stderiv.N and apply
    //                      the stderiv transform before projecting the raw
    //                      waveform onto the eigenvectors.
    // Independent flags (Pipeline-C), read off the resolved artifacts:
    // ... of the SHOWN space (SpaceFiles), not the .clu's.
    const QString nudgeMethod = ws.method;
    const bool spkIsTransformed = ws.spkTransformed;
    const bool fetIsStderiv     = ws.fetStderiv;
    // Legacy name retained for any downstream use that really means the
    // feature-space flag; nothing in nudge uses this directly after the
    // refactor below, but keep it for grep compatibility during review.
    const bool isStderivSession = fetIsStderiv;
    (void)isStderivSession;

    // PCA basis follows the session method: .pca.stderiv.N stores eigenvectors
    // on the (nChan-1) stderiv-space channels, paired with .fet.stderiv.N.
    const QString chosenPca = ws.pcaPath;

    if (QFileInfo::exists(chosenPca)) {
        // PCAE loader (libneurosuite-core): validates magic/version and reads the
        // block-wise body, and — crucially for the reprojection below — carries the
        // transform Method, so the spatial-derivative order is taken from the basis
        // itself rather than a separate YAML field.  Returns false (→ invalid, and
        // the loud refusal below fires) on bad magic / version / short read.
        if (!neurosuite::core::loadPca(chosenPca.toStdString(), pca))
            pca = PcaBasis{};
    }

    // ── Refuse to nudge when the PCA basis failed to load ────────────────
    // makeFetRow returns a fixed-size zero-filled row when pca.valid() is
    // false (it cannot reproject without eigenvectors).  The disk write at
    // line ~4767 was previously gated on `!fetRowWritten.empty()`, which
    // ALWAYS passes — the row has the right size, just zero contents — so
    // a missing or unreadable .pca[D].N file resulted in every spike's .fet
    // row being silently overwritten with zeros.  The in-memory update is
    // correctly guarded on pca.valid() (line ~4802), so on-disk and
    // in-memory diverge: features go to zero on disk while the cluster
    // looks normal in the GUI until the session is reopened.
    //
    // Loud failure is the right behaviour here.  Nudging without
    // reprojection is not actually well-defined (you'd shift timestamps
    // and waveforms but leave features pointing at the old position),
    // so refuse rather than producing an inconsistent state.
    if (!pca.valid()) {
        QString msg = QString(
            "[nudge] cluster %1: refusing to nudge — PCA basis (%2) "
            "could not be loaded.  Run process_pca / process_pca_stderiv "
            "to regenerate, or check file permissions.")
            .arg(clusterId).arg(chosenPca);
        qWarning().noquote() << msg;
        if (auto* sb = app() ? app()->statusBar() : nullptr)
            sb->showMessage(QString("Nudge refused: PCA basis (%1) "
                                    "not available.").arg(chosenPca), 8000);
        return false;
    }

    // Feature-reprojection path: requires a valid .pcaD basis AND a .fetD
    // feature file.  The PCA basis is only meaningful if we know whether it
    // was computed in stderiv space — fetIsStderiv encodes exactly that.
    const bool isStderivFet = fetIsStderiv && pca.valid();
    // .spk write path: transform only if the file on disk is actually in
    // stderiv space (Pipeline D).  Independent of whether .fet is stderiv.
    const bool isStderivSpk = spkIsTransformed;
    // Alias kept for comments / logs / future code that references
    // "isStderiv".  Do not use it inside the transform branches below —
    // use the specific flag that matches the branch's output target.
    const bool isStderiv = isStderivFet || isStderivSpk;
    (void)isStderiv;

    // ── Open .fil/.dat for waveform re-extraction ─────────────────────────
    // Session-wide: in the session directory, not beside the .spk, in a units
    // session (databank.hpp).
    const QString filPath = rawRecordingPath();
    FILE* filF = fopen(filPath.toLocal8Bit().constData(), "rb");
    const int64_t totalSamples = filF
        ? (static_cast<int64_t>(QFileInfo(filPath).size())
           / (static_cast<int64_t>(sizeof(short)) * totalNbChan))
        : 0LL;

    // Upper bound for timestamps: last sample at which a full waveform window
    // fits — i.e. the peak can sit at peakSamp0 and the window doesn't
    // run past the end of the recording.
    const int64_t maxValidTs = totalSamples > 0
        ? (totalSamples - static_cast<int64_t>(nSamp)
           + static_cast<int64_t>(peakSamp0))
        : static_cast<int64_t>(d.maxDimension(d.timeDimension()));

    // ── Open pending files for writing ────────────────────────────────────
    FILE* spkW = fopen(ws.spkWork.toLocal8Bit().constData(), "r+b");
    FILE* resW = fopen(pendingResPath.toLocal8Bit().constData(), "r+b");
    FILE* fetW = fopen(ws.fetWork.toLocal8Bit().constData(), "r+b");
    if (!resW || !fetW || !spkW) {
        if (spkW) fclose(spkW);
        if (resW) fclose(resW);
        if (fetW) fclose(fetW);
        if (filF) fclose(filF);
        return false;
    }

    // ── Per-spike waveform re-extraction helper ───────────────────────────
    // Reads raw waveform from .fil into channel-major layout [ch*nSamp+s].
    //
    // Also reads the raw sample at (startSample - 1) into `prevSample`: the
    // stderiv transform seeds its temporal difference from it when the
    // session's .spk was written that way (nudgeSeeded, below).
    const int64_t bytesPerSpike = static_cast<int64_t>(nChan) * nSamp * 2;

    // Super-sampled: the kernel spec (filled once the transform's order and seed
    // are known, below); the window comes back channel-major in the .spk's own
    // space (transformed when the .spk is), so the write and the projection take
    // it as it is.
    neurosuite::core::SpikeWindowSpec upCut;
    std::vector<int> upChans(groupChannels.begin(), groupChannels.end());
    bool upCutReady = false;
    auto extractWaveform = [&](int64_t ts, int phase,
                                std::vector<int16_t>& wav,
                                std::vector<int16_t>& prevSample) -> bool {
        wav.assign(static_cast<size_t>(nChan * nSamp), 0);
        prevSample.clear();
        if (!filF) return false;
        if (upFactor > 1) {
            if (!upCutReady) return false;
            return recutWindowCM(filF, totalSamples, ts - static_cast<int64_t>(upCut.peakSample), phase,
                                 upCut, wav.data());
        }
        const int64_t startSample = ts - static_cast<int64_t>(peakSamp0);
        if (startSample < 0 || startSample + nSamp > totalSamples) return false;

        // patch89: read (nSamp + 1) raw samples starting at (startSample - 1)
        // when we have a sample to spare; the leading sample feeds prev_sdiff.
        const bool hasPrev = (startSample >= 1);
        const int64_t readStart = hasPrev ? (startSample - 1) : startSample;
        const int nReadSamples  = nSamp + (hasPrev ? 1 : 0);

        const std::int64_t rawOff = static_cast<std::int64_t>(readStart)
                           * static_cast<std::int64_t>(totalNbChan) * 2;
        if (neurosuite::core::fseek64(filF, rawOff, SEEK_SET) != 0) return false;
        std::vector<int16_t> rawFrame(
            static_cast<size_t>(nReadSamples) * static_cast<size_t>(totalNbChan));
        if (fread(rawFrame.data(), 2, rawFrame.size(), filF) != rawFrame.size())
            return false;

        // Split rawFrame: when hasPrev, sample 0 of rawFrame is the prev
        // sample; samples [1..nSamp] are the spike window.  When !hasPrev,
        // all nSamp samples are the spike window.
        if (hasPrev) {
            prevSample.resize(static_cast<size_t>(nChan));
            for (int ci = 0; ci < nChan; ++ci)
                prevSample[static_cast<size_t>(ci)] =
                    rawFrame[static_cast<size_t>(groupChannels[ci])];
        }
        const int wavOffset = hasPrev ? 1 : 0;
        for (int s = 0; s < nSamp; ++s)
            for (int ci = 0; ci < nChan; ++ci)
                wav[static_cast<size_t>(ci * nSamp + s)] =
                    rawFrame[static_cast<size_t>((s + wavOffset) * totalNbChan
                             + groupChannels[ci])];
        return true;
    };

    // ── Stderiv transform: matches ndm_extractspikes_stderiv exactly ──────
    // Returns transformed waveform in sample-major layout [s*nChan+ch]
    // (ALL nChan channels, including the linearly-dependent last one).
    //
    // prevRaw: the raw sample before the window.  The temporal first-difference
    // is seeded with its spatial derivative when the session's .spk was written
    // that way (nudgeSeeded); see the comment on `prev` inside the body.
    // Saturation counters — populated by applyStderivTransform via lambda
    // capture-by-reference.  Reported once after the main loop.  The int16
    // .spk format inherently clips spatial derivatives that exceed ±32768,
    // and temporal first-differences between two identically-saturated
    // samples are exactly 0 (sd[s] - sd[s-1] = -32768 - -32768 = 0).  This
    // produces visible "zero plateau" segments on the largest-amplitude
    // spikes in a cluster — a property of the canonical pipeline, not a
    // nudge bug, but worth surfacing so it can be distinguished from real
    // corruption.
    int64_t spatialClampCount  = 0;
    int64_t temporalClampCount = 0;
    int64_t temporalZeroCount  = 0;  // # of (sd - prev = 0) events

    // ── Spatial-derivative order: taken from the basis, not the YAML ─────
    // The canonical pipeline (process_extractspikes_stderiv) supports four
    // spatial-derivative modes:
    //   0 = SDIFF_NONE       (pass-through, no spatial transform)
    //   1 = SDIFF_FIRST      (val − val[ci+1], or val − val[ci-1] at the edge)
    //   2 = SDIFF_LAPLACIAN  (val − ½(val[ci-1] + val[ci+1]) at interior)
    //   3 = SDIFF_ALLPAIRS   (nChan·val − Σ val)
    // Reprojection MUST apply the SAME order the .pcaD basis was built with, or
    // the new waveform lands off-axis in the eigenvector subspace.  Earlier
    // builds read this from two session-YAML copies (extraction + ndm_pca) that
    // "should agree, else refuse"; the PCAE basis is now self-describing — its
    // Method encodes the order — so it is the single authority and the YAML
    // lookup is gone (spatialOrder()'s enum values 0..3 are exactly the modes
    // above).  pca is valid here (we refused above otherwise); the ALLPAIRS
    // fallback only covers a non-temporal-diff method, which should not reach
    // this transform.
    int kSdiffOrder = neurosuite::core::hasTemporalDiff(pca.method)
        ? static_cast<int>(neurosuite::core::spatialOrder(pca.method))
        : 3;  // SDIFF_ALLPAIRS

    // A custom difference pattern is not encoded in the basis method (which
    // reports all-pairs), so consult the session; if this group carries one,
    // switch to the custom operator (kSdiffOrder = 4) with the parsed partner
    // map.  On parse failure or channel-count mismatch we keep the basis order.
    std::vector<int> nudgePartner, nudgeSetOff, nudgeSetMem;
    neurosuite::core::ChannelExprSet nudgeExpr;
    if (neurosuite::core::hasTemporalDiff(pca.method) && !parameterFile.isEmpty()) {
        // The token of the waveforms the nudge rewrites: the shown space's.
        const SdiffPattern sp = sdiffPatternForMethod(parameterFile, electrodeGroupID,
                                                      nChan, d.getTotalNbChannels(),
                                                      ws.method);
        if (sp.applied) {
            nudgePartner = sp.partner;
            nudgeSetOff  = sp.setOff;
            nudgeSetMem  = sp.setMem;
            nudgeExpr    = sp.expr;
            kSdiffOrder  = static_cast<int>(sp.order);   // 4 = custom, 5 = reference-set, 6 = expressions
        }
    }
    NS3_DIAG() << "[nudge] sdiffOrder=" << kSdiffOrder
               << " (from basis method=" << static_cast<int>(pca.method)
               << "; 0=none 1=first 2=laplacian 3=allpairs 4=custom 5=custom-car 6=expressions)";

    // Dump the channel gather order and (custom) partner map actually in use so
    // a suspected channel reversal / wrong operator can be checked against how
    // this group was extracted: the gather must match ndm_extractspikes' -c list
    // and the partner map must match ndm_extractspikes_stderiv's -P pattern (the
    // operator the .spk/.pcaD the nudge reprojects onto were built with).  A basis
    // extracted with a custom pattern reports all-pairs, so the session is the
    // sole authority; a mismatch here diverges every nudged spike.
    {
        QString chStr, pStr;
        for (int gi = 0; gi < groupChannels.size(); ++gi)
            chStr += QString::number(groupChannels[gi])
                   + (gi + 1 < groupChannels.size() ? QStringLiteral(" ") : QString());
        for (size_t gi = 0; gi < nudgePartner.size(); ++gi)
            pStr += QString::number(nudgePartner[gi])
                  + (gi + 1 < nudgePartner.size() ? QStringLiteral(" ") : QString());
        NS3_DIAG() << "[nudge] gather channels (extraction order, global 0-based): ["
                   << chStr << "]";
        if (!nudgePartner.empty())
            NS3_DIAG() << "[nudge] custom partner map (within-group 0-based; ci -> ci minus "
                          "partner[ci]; last position = dropped root): [" << pStr << "]";
    }

    // Seed convention of the stderiv .spk being nudged (see detectSpkSeeding):
    // judged from the first spikes of the group's pending .spk / .res, so a
    // nudged spike matches the rest of the file and the basis fit on it.
    bool nudgeSeeded = true;
    if (spkIsTransformed && filF && upFactor == 1) {   // a super-sampled .spk's sample 0 is an interpolated tick
        std::vector<int64_t> chkTs;
        std::vector<int16_t> chkS0;   // [i * nChan + ci]
        FILE* rs = fopen(pendingResPath.toLocal8Bit().constData(), "rb");
        FILE* ss = fopen(ws.spkWork.toLocal8Bit().constData(), "rb");
        if (rs && ss) {
            const size_t rowElems = static_cast<size_t>(nChan) * static_cast<size_t>(nSamp);
            std::vector<int16_t> rowBuf(rowElems);
            for (int i = 0; i < 256; ++i) {
                int64_t t = 0;
                if (fread(&t, sizeof(int64_t), 1, rs) != 1) break;
                if (fread(rowBuf.data(), sizeof(int16_t), rowElems, ss) != rowElems) break;
                chkTs.push_back(t);
                chkS0.insert(chkS0.end(), rowBuf.begin(), rowBuf.begin() + nChan);  // sample-major: sample 0 first
            }
        }
        if (rs) fclose(rs);
        if (ss) fclose(ss);
        const auto conv = detectSpkSeeding(
            filPath, totalNbChan, groupChannels, nSamp, peakSamp0,
            static_cast<neurosuite::core::SdiffOrder>(kSdiffOrder),
            nudgePartner.empty() ? nullptr : nudgePartner.data(),
            nudgeSetOff.empty()  ? nullptr : nudgeSetOff.data(),
            nudgeSetMem.empty()  ? nullptr : nudgeSetMem.data(),
            nudgeExpr.empty()    ? nullptr : &nudgeExpr,
            static_cast<int64_t>(chkTs.size()),
            [&](int64_t i) { return chkTs[static_cast<size_t>(i)]; },
            [&](int64_t i, int ci) {
                return chkS0[static_cast<size_t>(i) * static_cast<size_t>(nChan)
                             + static_cast<size_t>(ci)]; });
        nudgeSeeded = (conv != neurosuite::core::StderivSeeding::Zero);
        NS3_DIAG() << "[nudge] stderiv .spk seed convention:"
                   << (conv == neurosuite::core::StderivSeeding::Previous ? "previous sample"
                       : conv == neurosuite::core::StderivSeeding::Zero   ? "zero (older extractor)"
                                                                          : "undetermined, using previous sample");
    }
    if (upFactor > 1) {
        upCut.nSamp = d.baseNbSamplesPerWaveform(); upCut.peakSample = d.basePeakSampleIndex() - 1;
        upCut.totalNbChannels = totalNbChan; upCut.groupChannels = upChans.data(); upCut.nChan = nChan;
        upCut.supersample = upFactor;
        upCut.interp = supersampleInterpFor(ws.spkWork, featureMethod(ws.spkWork), upFactor);   // the file's own interpolator
        upCut.applyTransform = isStderivSpk;
        upCut.order = static_cast<neurosuite::core::SdiffOrder>(kSdiffOrder);
        upCut.partner = nudgePartner.empty() ? nullptr : nudgePartner.data();
        upCut.setOff  = nudgeSetOff.empty()  ? nullptr : nudgeSetOff.data();
        upCut.setMem  = nudgeSetMem.empty()  ? nullptr : nudgeSetMem.data();
        upCut.expr    = nudgeExpr.empty()    ? nullptr : &nudgeExpr;
        upCut.seedFromPrevious = nudgeSeeded;
        upCutReady = true;
    }

    auto applyStderivTransform = [&](const std::vector<int16_t>& wavCM,
                                     const std::vector<int16_t>& prevRaw,
                                     std::vector<int16_t>& out) {
        // wavCM: channel-major [ch*nSamp+s]
        // out:   sample-major  [s*nChan+ch]
        out.resize(static_cast<size_t>(nSamp * nChan));

        // Spatial derivative of channel ci at one time sample; V(cj) returns
        // that sample's raw value on group channel cj.  Shared by the window
        // samples and the seed sample before the window.  The arithmetic is
        // neurosuite::core::spatialDerivBy (stderiv_transform.hpp), the one
        // definition the extractor uses too, rounded like the extractor; the
        // caller clamps to int16 and counts the clamps.
        auto spatialAt = [&](auto V, int ci) -> int {
            return static_cast<int>(std::lround(neurosuite::core::spatialDerivBy(
                static_cast<neurosuite::core::SdiffOrder>(kSdiffOrder), V, ci, nChan,
                nudgePartner.empty() ? nullptr : nudgePartner.data(),
                nudgeSetOff.empty()  ? nullptr : nudgeSetOff.data(),
                nudgeSetMem.empty()  ? nullptr : nudgeSetMem.data(),
                nudgeExpr.empty()    ? nullptr : &nudgeExpr)));
        };

        // Step 1: spatial derivative (matches process_extractspikes_stderiv
        // computeSDiff for each mode).  Result lands in `out` in the
        // sample-major layout that matches the canonical Pass 2 writer.
        for (int s = 0; s < nSamp; ++s) {
            // Cache the channel values at this time-sample for cheap
            // intra-channel access in modes 1 (FIRST) and 2 (LAPLACIAN).
            // We read channel-major wavCM[ci * nSamp + s].
            for (int ci = 0; ci < nChan; ++ci) {
                int sd = spatialAt([&](int cj) {
                    return static_cast<int>(wavCM[static_cast<size_t>(cj * nSamp + s)]); }, ci);
                if (sd >  32767) { sd =  32767; ++spatialClampCount; }
                else if (sd < -32768) { sd = -32768; ++spatialClampCount; }
                out[static_cast<size_t>(s * nChan + ci)] = static_cast<int16_t>(sd);
            }
        }

        // Seed the temporal difference the way this session's .spk was written
        // (nudgeSeeded, detected above): with the spatial derivative of the raw
        // sample before the window, as process_extractspikes_stderiv -R (what
        // ndm_extractspikes runs since the detect/extract split) does, or with 0
        // for files from the older single-pass extractor.  The PCA basis was fit
        // on the file, so a nudged spike written the other way would sit at a
        // fixed offset in feature space.  prevRaw is empty for a window at the
        // start of the file, which is seeded with 0 either way.
        std::vector<int16_t> prev(static_cast<size_t>(nChan), 0);
        if (nudgeSeeded && prevRaw.size() == static_cast<size_t>(nChan))
            for (int ci = 0; ci < nChan; ++ci) {
                int sd = spatialAt([&](int cj) {
                    return static_cast<int>(prevRaw[static_cast<size_t>(cj)]); }, ci);
                if (sd >  32767) sd =  32767;
                else if (sd < -32768) sd = -32768;
                prev[static_cast<size_t>(ci)] = static_cast<int16_t>(sd);
            }

        // Step 2: temporal first-difference in-place, using prev as the
        // baseline for output sample 0.
        for (int s = 0; s < nSamp; ++s) {
            int16_t* row = out.data() + s * nChan;
            for (int ci = 0; ci < nChan; ++ci) {
                const int16_t sd  = row[ci];
                int diff = static_cast<int>(sd)
                         - static_cast<int>(prev[static_cast<size_t>(ci)]);
                if (diff >  32767) { diff =  32767; ++temporalClampCount; }
                else if (diff < -32768) { diff = -32768; ++temporalClampCount; }
                if (diff == 0 && s > 0) ++temporalZeroCount;
                prev[static_cast<size_t>(ci)] = sd;  // save SD, not diff
                row[ci] = static_cast<int16_t>(diff);
            }
        }
    };

    // ── Feature projection helper ─────────────────────────────────────────
    // wav: channel-major [ch*nSamp+s] — raw OR stderiv depending on isStderiv.
    // prevRaw: the raw sample before the window; seeds the stderiv transform
    //          when the session's .spk was written that way (nudgeSeeded).
    // Returns full feature row (nFeatCols int64_t + timestamp placeholder).
    auto makeFetRow = [&](int64_t ts,
                          const std::vector<int16_t>& wavRaw,
                          const std::vector<int16_t>& prevRaw,
                          dataType spikeRow) -> std::vector<int64_t>
    {
        std::vector<int64_t> row(static_cast<size_t>(timeDim), 0LL);
        if (!pca.valid()) return row;

        // For stderiv mode: apply spatial+temporal derivative to raw waveform.
        // The derivative is applied in sample-major [s*nChan+ci] space then
        // projected using channel-major indexing into the .pca.N eigenvectors.
        // We build a compact derivative buffer in sample-major layout.
        std::vector<double> xform;  // [s * pca.nCh + ch] after derivative
        if (isStderivFet) {
            // Apply the exact same transform as ndm_extractspikes_stderiv
            // (integer arithmetic, all nChan channels).
            // Then use first pca.nCh = nChan-1 channels for projection
            // (last channel is linearly dependent and excluded from PCA).
            std::vector<int16_t> sdWav;
            applyStderivTransform(wavRaw, prevRaw, sdWav);  // sample-major [s*nChan+ch]
            const int kCh = pca.nCh;  // = nChan - 1
            xform.resize(static_cast<size_t>(nSamp * kCh));
            for (int s = 0; s < nSamp; ++s)
                for (int ci = 0; ci < kCh; ++ci)
                    xform[static_cast<size_t>(s * kCh + ci)] =
                        static_cast<double>(sdWav[static_cast<size_t>(s*nChan+ci)]);
        }

        // Same kernel as the realign row builder; only the sample source
        // differs -- the spatially differentiated buffer is sample-major.
        klusters::projectSpikeOntoPca(
            pca,
            [&](int ch, int j) {
                return isStderivFet
                    ? xform[static_cast<size_t>((pca.recShift + j) * pca.nCh + ch)]
                    : static_cast<double>(
                          wavRaw[static_cast<size_t>(ch * nSamp + pca.recShift + j)]);
            },
            row.data());

        // Extra feature columns (non-PCA, e.g. peak amplitude): preserve
        // the existing in-memory values rather than writing zeros.
        const int nPcaFeats = pca.nCh * pca.nComp;
        for (int col = nPcaFeats; col < nFeatCols; ++col)
            row[static_cast<size_t>(col)] =
                static_cast<int64_t>(clusteringData->featureValue(
                    spikeRow, static_cast<int>(col + 1)));

        row[static_cast<size_t>(nFeatCols)] = ts;
        return row;
    };

    // ── Main loop ─────────────────────────────────────────────────────────
    SortableTable spkTable;
    if (!clusteringData->spikePositions(clusterId, spkTable)) {
        fclose(spkW); fclose(resW); fclose(fetW);
        if (filF) fclose(filF);
        return false;
    }
    const int64_t N = static_cast<int64_t>(spkTable.nbOfColumns());

    // ── Pre-nudge invariant self-check ───────────────────────────────────
    // Klusters' nudge — and any other tool that re-reads .fil at .res
    // offsets — assumes:
    //
    //     .spk[i] peak  ≡  .fil at file-sample .res[i]
    //
    // This holds after canonical extractspikes (writes refined-peak
    // position to .res) and after the patched alignspikes (updates .res
    // to extTs = resTs + shifts).  An unpatched alignspikes leaves .res
    // pointing at the original detection-threshold position while
    // re-extracting .spk centred on the refined peak — every nudge then
    // lands at a window mispositioned by `shifts[i]` samples relative
    // to where the peak actually is in .fil.
    //
    // Detect this by reading the on-disk .spk for a small sample of
    // spikes (first, middle, last in the cluster), finding the
    // sum-|stderiv| peak position within the spike window, and comparing
    // to peakSamp0.  A consistent offset across the sample indicates the
    // invariant is broken; warn loudly so the user can re-run the
    // patched pipeline rather than producing more corrupted data.
    {
        const QString readPath = ws.spkWork;
        FILE* fr = fopen(readPath.toLocal8Bit().constData(), "rb");
        if (fr && N > 0) {
            const std::vector<int64_t> probeIdx = {
                0,
                N / 2,
                N - 1,
            };
            std::vector<int> argmaxOffsets;
            argmaxOffsets.reserve(probeIdx.size());
            std::vector<int16_t> buf(static_cast<size_t>(nChan * nSamp));
            for (int64_t pIdx : probeIdx) {
                if (pIdx < 0 || pIdx >= N) continue;
                const dataType row = static_cast<dataType>(
                    spkTable(1, static_cast<dataType>(pIdx + 1)));
                const int64_t pos0 = static_cast<int64_t>(row) - 1;
                if (neurosuite::core::fseek64(fr, pos0 * static_cast<std::int64_t>(bytesPerSpike),
                           SEEK_SET) != 0) continue;
                if (fread(buf.data(), 2, buf.size(), fr) != buf.size())
                    continue;
                // Sum |.spk| across channels per sample; in stderiv mode
                // this peaks at the refined-peak position; in raw mode it
                // peaks at the same place modulo sign (we use abs so sign
                // doesn't matter).  Layout depends on isStderivSpk: stderiv
                // is sample-major [s*nChan+c], raw is channel-major.
                int bestS = 0;
                int64_t bestE = -1;
                for (int s = 0; s < nSamp; ++s) {
                    int64_t e = 0;
                    for (int ci = 0; ci < nChan; ++ci) {
                        const size_t k = isStderivSpk
                            ? static_cast<size_t>(s * nChan + ci)
                            : static_cast<size_t>(ci * nSamp + s);
                        e += std::abs(static_cast<int>(buf[k]));
                    }
                    if (e > bestE) { bestE = e; bestS = s; }
                }
                argmaxOffsets.push_back(bestS - peakSamp0);
            }
            fclose(fr);
            // Median absolute offset across the probes.  If the median is
            // > 1 sample, the .spk peak is consistently NOT at peakSamp0
            // — strongly suggests the .res/.spk invariant is broken.
            if (argmaxOffsets.size() >= 2) {
                std::vector<int> abs_off;
                abs_off.reserve(argmaxOffsets.size());
                for (int o : argmaxOffsets) abs_off.push_back(std::abs(o));
                std::sort(abs_off.begin(), abs_off.end());
                const int median = abs_off[abs_off.size() / 2];
                if (median > 1) {
                    // The cluster's .spk peaks don't sit at peakSamp0.
                    // This is NOT something nudge introduces — it's a
                    // pre-existing condition (most often a stale .par.N
                    // peakSampleIndex, or .spk written by an old
                    // ndm_alignspikes that didn't update .res).
                    //
                    // Nudge is a rigid time translation: it shifts every
                    // .res[i] by delta and re-reads the .fil window at
                    // (newRes - peakSamp0).  Whatever within-window
                    // alignment existed before the nudge is preserved
                    // afterward — the median offset will still be
                    // `median` samples after this operation.
                    //
                    // We used to refuse here, but that conflates two
                    // independent concerns: window-internal peak position
                    // (what `median` measures) and timestamp accuracy
                    // (what nudge corrects).  The user's nudge intent
                    // doesn't depend on the former, so we proceed and
                    // just inform them.
                    QString offTxt;
                    for (int o : argmaxOffsets)
                        offTxt += QString::number(o) + ' ';
                    qInfo().noquote() << QString(
                        "[nudge] cluster %1: existing alignment off by %2 "
                        "samples (peakSamp0=%3, per-probe offsets: %4); "
                        "nudge will preserve the offset.")
                        .arg(clusterId).arg(median).arg(peakSamp0)
                        .arg(offTxt.trimmed());
                    if (auto* sb = app() ? app()->statusBar() : nullptr)
                        sb->showMessage(QString(
                            "Cluster %1: existing alignment off by %2 "
                            "samples; nudge will preserve the offset.")
                            .arg(clusterLabel(clusterId)).arg(median), 5000);
                    // Fall through — proceed with the nudge.
                }
            }
        } else if (fr) {
            fclose(fr);
        }
    }

    // Defensive accounting — surface I/O failures rather than silently
    // writing at stale positions.  These should normally remain zero.
    int64_t spkSeekFail   = 0;
    int64_t resSeekFail   = 0;
    int64_t fetSeekFail   = 0;
    int64_t shortSpkWrite = 0;
    int64_t shortResWrite = 0;
    int64_t shortFetWrite = 0;
    int64_t boundarySkip  = 0;  // extractWaveform returned false
    int64_t fetReadback   = 0;  // # spikes whose .fet readback differed from intended
    int64_t spkReadback   = 0;  // # spikes whose .spk readback differed from intended

    // Per-spike trace mode: when NS3_VERBOSE is set, dump detailed numbers for
    // the first nudged spike so the user can verify that:
    //   (a) extractWaveform is reading exactly nSamp consecutive samples from
    //       the right offset (no half-window mismatch),
    //   (b) applyStderivTransform produces values that match what
    //       process_extractspikes_stderiv would on the same raw window,
    //   (c) the on-disk .fet bytes after our write match the values we asked
    //       to write (ruling out concurrent thread interference),
    //   (d) the feature delta is in line with what process_refeaturize_stderiv
    //       would compute for a +1-sample shift of the same spike.
    // The reference computation can be reproduced offline by running:
    //   process_refeaturize_stderiv -p session.pcaD.G -w nSamp -n (nChan-1)
    //                                -i one-spike-index session.spkD.G
    // on the .spkD slice corresponding to the nudged spike.
    const bool traceFirst = qEnvironmentVariableIsSet("NS3_VERBOSE");

    // ── Mean-waveform dump (gated by NUDGE_DUMP_MEAN env var) ─────────────
    // When enabled, walk every spike in the cluster twice — once before the
    // main rewrite loop and once after — accumulating the mean waveform
    // straight from the bytes on disk in .spk.pending.  Both means are
    // written to a single text file in the session directory so the user
    // can upload it and we can plot before/after side by side.  This is
    // the most direct test for "nudge moves the post-peak portion of the
    // waveform by more than the pre-peak portion": if true, the after-mean
    // will show a non-uniform horizontal shift relative to the before-mean.
    // Reads use a separate read-only FILE* so we don't perturb the spkW
    // cursor that the main loop relies on.
    const bool dumpMean = qEnvironmentVariableIsSet("NUDGE_DUMP_MEAN");
    auto computeMean = [&](std::vector<double>& meanCM /* [ch*nSamp+s] */)
                          -> int64_t {
        meanCM.assign(static_cast<size_t>(nChan * nSamp), 0.0);
        FILE* fr = fopen(ws.spkWork.toLocal8Bit().constData(), "rb");
        if (!fr) return 0;
        std::vector<int16_t> buf(static_cast<size_t>(nChan * nSamp));
        int64_t nRead = 0;
        for (int64_t i = 0; i < N; ++i) {
            const dataType row = static_cast<dataType>(
                spkTable(1, static_cast<dataType>(i + 1)));
            const int64_t pos0 = static_cast<int64_t>(row) - 1;
            if (neurosuite::core::fseek64(fr, pos0 * static_cast<std::int64_t>(bytesPerSpike),
                       SEEK_SET) != 0) continue;
            if (fread(buf.data(), 2, buf.size(), fr) != buf.size()) continue;
            // .spk layout is sample-major [s*nChan+ci]; accumulate to
            // channel-major mean buffer [ci*nSamp+s] so the file dump
            // reads naturally one channel at a time.
            for (int s = 0; s < nSamp; ++s)
                for (int ci = 0; ci < nChan; ++ci)
                    meanCM[static_cast<size_t>(ci * nSamp + s)] +=
                        buf[static_cast<size_t>(s * nChan + ci)];
            ++nRead;
        }
        fclose(fr);
        if (nRead > 0)
            for (auto& v : meanCM)
                v /= static_cast<double>(nRead);
        return nRead;
    };

    std::vector<double> meanBefore;
    int64_t nReadBefore = 0;
    if (dumpMean) nReadBefore = computeMean(meanBefore);

    //Overlay batch for the nudge's rewritten records (epoch-snapshot
    //step 7); published after the loop.  Not revertible: the nudge has no
    //reject path (pendingRealign never learns of it).
    QHash<qint64, std::shared_ptr<const QByteArray>> overlayBatch;
    std::vector<int64_t> nudgeMoved;   // rows whose time changed (followMovedSpikes)
    nudgeMoved.reserve(static_cast<size_t>(N));
    // A row the recording does not hold (a residual spike's) is cut from its extended
    // record (formats/spkx.md), which is in the .spk's own space: written as it is and
    // projected as it is.  Not in a super-sampled space, and not when the features are
    // of another space than the .spk (a raw .spk under stderiv features): such a row
    // stays where it is, like one at the recording's edge.
    const std::shared_ptr<const neurofileio::SpkxFile> extRecords = extendedRecords(featureMethod(ws.spkCommitted));
    const bool extUsable = upFactor == 1 && isStderivFet == isStderivSpk;
    int64_t extendedCut = 0, extendedLeft = 0;
    // The .res stays in time order: a spike the nudge would move past the spike of the row
    // before or after it stays where it is (resorder::keepInOrder; the realign does the same).
    std::unordered_set<int64_t> heldBack;
    nudgeHeldBack = 0;
    {
        bool okAll = false;
        const std::vector<int64_t> allRes = neurofileio::readResAuto(pendingResPath.toLocal8Bit().toStdString(), &okAll);
        if (okAll && static_cast<qint64>(allRes.size()) == static_cast<qint64>(d.totalNbOfSpikes())) {
            std::vector<int64_t> rows, oldT, newT;
            rows.reserve(static_cast<size_t>(N)); oldT.reserve(static_cast<size_t>(N)); newT.reserve(static_cast<size_t>(N));
            for (int64_t i = 0; i < N; ++i) {
                const int64_t pos0 = static_cast<int64_t>(spkTable(1, static_cast<dataType>(i + 1))) - 1;
                if (pos0 < 0 || pos0 >= static_cast<int64_t>(allRes.size())) continue;
                const int64_t t = allRes[static_cast<size_t>(pos0)];
                int64_t nt = t + deltaSamples;
                if (nt < 0) nt = 0;
                if (maxValidTs > 0 && nt > maxValidTs) nt = maxValidTs;
                rows.push_back(pos0); oldT.push_back(t); newT.push_back(nt);
            }
            for (const std::size_t k : resorder::keepInOrder(allRes, rows, oldT, newT)) heldBack.insert(rows[k]);
            nudgeHeldBack = static_cast<int64_t>(heldBack.size());
        } else {
            qWarning() << "[nudge] could not read the session's times to keep them in order:" << pendingResPath;
        }
    }
    for (int64_t i = 0; i < N; ++i) {
        const dataType row  = static_cast<dataType>(
            spkTable(1, static_cast<dataType>(i + 1)));
        const int64_t  pos0 = static_cast<int64_t>(row) - 1;

        // Read the authoritative old timestamp from .res.pending rather than
        // the .fetD copy in the features array.  The .fetD timestamp column may
        // have been zeroed by an earlier buggy build (gotWav=false wrote zeros);
        // .res.pending is always written atomically per spike and is safe to use.
        int64_t oldTs64 = 0;
        if (neurosuite::core::fseek64(resW, static_cast<std::int64_t>(pos0) * static_cast<std::int64_t>(sizeof(int64_t)),
                   SEEK_SET) != 0) {
            ++resSeekFail;
            oldTs64 = static_cast<int64_t>(clusteringData->featureValue(row, timeDim));
        } else if (fread(&oldTs64, sizeof(int64_t), 1, resW) != 1) {
            oldTs64 = static_cast<int64_t>(clusteringData->featureValue(row, timeDim));
        }
        const dataType oldTs = static_cast<dataType>(oldTs64);
        dataType newTs = oldTs + static_cast<dataType>(deltaSamples);
        if (newTs < 0) newTs = 0;
        if (maxValidTs > 0 && newTs > static_cast<dataType>(maxValidTs))
            newTs = static_cast<dataType>(maxValidTs);
        if (heldBack.count(pos0)) newTs = oldTs;          // would pass a neighbour: stays
        if (newTs != oldTs) nudgeMoved.push_back(pos0);

        const int64_t ts64 = static_cast<int64_t>(newTs);

        // Capture the in-memory feature row BEFORE the write, so we can show
        // the user the feature delta and compare against an offline reference.
        std::vector<int64_t> oldFetRow;
        if (traceFirst && i == 0 && pca.valid()) {
            oldFetRow.reserve(static_cast<size_t>(nFeatCols));
            for (int col = 0; col < nFeatCols; ++col)
                oldFetRow.push_back(static_cast<int64_t>(
                    clusteringData->featureValue(row, col + 1)));
        }

        // Re-extract waveform at new timestamp; prevSample (the raw sample
        // before the window) seeds the stderiv transform when nudgeSeeded.
        std::vector<int16_t> wav;
        std::vector<int16_t> prevSample;
        const int spikePhase = (upFactor > 1 && phaseCol >= 0)
            ? static_cast<int>(clusteringData->featureValue(row, phaseCol + 1)) : 0;
        const bool hasExtended = extRecords && neurofileio::spkxFind(*extRecords, pos0) >= 0;
        bool gotWav = false;
        if (hasExtended) {
            wav.assign(static_cast<size_t>(nChan * nSamp), 0);
            gotWav = extUsable && spkxcut::cutChannelMajor(extRecords.get(), pos0, ts64, wav.data()) == spkxcut::Cut::Done;
            ++(gotWav ? extendedCut : extendedLeft);
        } else {
            gotWav = extractWaveform(ts64, spikePhase, wav, prevSample);
            if (!gotWav) ++boundarySkip;
        }

        // Write .spk at new position.  Use spkIsTransformed (via isStderivSpk),
        // not the feature-space flag: .spk format is independent of .fet format.
        std::vector<int16_t> spkRowWritten;  // kept for trace + readback
        if (gotWav) {
            if (neurosuite::core::fseek64(spkW, static_cast<std::int64_t>(pos0) * static_cast<std::int64_t>(bytesPerSpike),
                       SEEK_SET) != 0) {
                ++spkSeekFail;
            } else if (isStderivSpk && upFactor == 1 && !hasExtended) {
                // stderiv pipeline: .spk stores transformed waveform
                // (all nChan channels, sample-major, matching ndm_extractspikes_stderiv)
                applyStderivTransform(wav, prevSample, spkRowWritten);
                const size_t want = static_cast<size_t>(nChan * nSamp);
                if (fwrite(spkRowWritten.data(), 2, want, spkW) != want) ++shortSpkWrite;
            } else {
                // raw pipeline: convert channel-major → sample-major
                spkRowWritten.assign(static_cast<size_t>(nChan * nSamp), 0);
                for (int s = 0; s < nSamp; ++s)
                    for (int ch = 0; ch < nChan; ++ch)
                        spkRowWritten[static_cast<size_t>(s * nChan + ch)] =
                            wav[static_cast<size_t>(ch * nSamp + s)];
                const size_t want = static_cast<size_t>(nChan * nSamp);
                if (fwrite(spkRowWritten.data(), 2, want, spkW) != want) ++shortSpkWrite;
            }
        }

        // Write .res — but ONLY when the new waveform was successfully
        // extracted from .fil.  When the new window crosses a recording
        // boundary, extractWaveform returns false and .spk / .fet writes
        // are skipped below, leaving stale waveform/feature content on
        // disk.  If we still updated .res in that case, the spike's .res
        // timestamp would no longer match the .spk window position — the
        // .res/.spk invariant the entire pipeline depends on (.spk[i] peak
        // ≡ .fil at .res[i]) breaks for the affected spikes.  Visible
        // symptom: a small fraction of cluster spikes show waveforms
        // shifted by deltaSamples relative to where their .res says.
        // Boundary spikes therefore stay at their original timestamp —
        // counted via boundarySkip and reported in the summary so the
        // user can see how many spikes were left behind.
        if (gotWav) {
            if (neurosuite::core::fseek64(resW, static_cast<std::int64_t>(pos0) * static_cast<std::int64_t>(sizeof(int64_t)),
                       SEEK_SET) != 0) {
                ++resSeekFail;
            } else if (fwrite(&ts64, sizeof(int64_t), 1, resW) != 1) {
                ++shortResWrite;
            }
        }

        // Reproject and write .fet — only when waveform was successfully read.
        // When gotWav=false (spike at recording boundary or .fil unreadable),
        // preserve the existing feature values rather than zeroing them out.
        std::vector<int64_t> fetRowWritten;
        if (gotWav) {
            if (upFactor > 1 || hasExtended) {
                // The window is already in the .spk's space (the kernel applied
                // the transform, or it is an extended record's): project it as the
                // realign does; extras and the phase column keep their in-memory values.
                fetRowWritten.assign(static_cast<size_t>(timeDim), 0LL);
                if (pca.valid() && pca.nCh <= nChan) {
                    klusters::projectSpikeOntoPca(
                        pca,
                        [&](int ch, int j) {
                            return static_cast<double>(wav[static_cast<size_t>(ch * nSamp + pca.recShift + j)]);
                        },
                        fetRowWritten.data());
                    const int nPcaFeats = pca.nCh * pca.nComp;
                    for (int col = nPcaFeats; col < nFeatCols; ++col)
                        fetRowWritten[static_cast<size_t>(col)] =
                            static_cast<int64_t>(clusteringData->featureValue(row, col + 1));
                    fetRowWritten[static_cast<size_t>(nFeatCols)] = ts64;
                } else {
                    fetRowWritten.clear();
                }
            } else
            fetRowWritten = makeFetRow(ts64, wav, prevSample, row);
            if (!fetRowWritten.empty()) {
                // Update on-disk .fetD
                const std::int64_t fetOff = static_cast<std::int64_t>(sizeof(int32_t))
                    + static_cast<std::int64_t>(pos0) * static_cast<std::int64_t>(timeDim)
                      * static_cast<std::int64_t>(sizeof(int64_t));
                if (neurosuite::core::fseek64(fetW, fetOff, SEEK_SET) != 0) {
                    ++fetSeekFail;
                } else {
                    const size_t want = static_cast<size_t>(timeDim);
                    if (fwrite(fetRowWritten.data(), sizeof(int64_t), want, fetW) != want)
                        ++shortFetWrite;
                    fflush(fetW);
                }

                // Read-back verification: confirm the bytes on disk now match
                // what we asked to write.  A mismatch would indicate either a
                // concurrent writer (no other code path should be touching
                // .fetD.pending while nudge holds spkW/resW/fetW open) or a
                // filesystem-level reorder; either is a bug we want to catch.
                if (neurosuite::core::fseek64(fetW, fetOff, SEEK_SET) == 0) {
                    std::vector<int64_t> rb(static_cast<size_t>(timeDim), 0LL);
                    const size_t got = fread(rb.data(), sizeof(int64_t),
                                             static_cast<size_t>(timeDim), fetW);
                    if (got == static_cast<size_t>(timeDim)) {
                        for (int col = 0; col < timeDim; ++col) {
                            if (rb[static_cast<size_t>(col)]
                                != fetRowWritten[static_cast<size_t>(col)]) {
                                ++fetReadback;
                                break;
                            }
                        }
                    }
                }

                // Update in-memory feature table (PCA dims only).
                // updateFeatureRow explicitly excludes the timestamp
                // column (see Data::updateFeatureRow), so we have to
                // call updateTimestamp separately — otherwise the
                // in-memory `.fet` time column stays at oldTs while the
                // on-disk one has been advanced to newTs.  Anything that
                // reads the in-memory feature table (autocorrelogram,
                // refractory-violation panel, error matrix) would
                // continue to show the cluster at its pre-nudge
                // timestamps until the session is closed and reopened.
                if (pca.valid()) {
                    QList<dataType> vals;
                    vals.reserve(nFeatCols);
                    for (int col = 0; col < nFeatCols; ++col)
                        vals.append(static_cast<dataType>(
                            fetRowWritten[static_cast<size_t>(col)]));
                    clusteringData->updateFeatureRow(row, vals);
                    clusteringData->updateTimestamp(row, newTs);
                }
            }
        }

        // Stage the rewritten record for the overlay publish below.
        if (gotWav && !spkRowWritten.empty())
            overlayBatch.insert(
                static_cast<qint64>(pos0) * static_cast<qint64>(bytesPerSpike),
                std::make_shared<const QByteArray>(
                    reinterpret_cast<const char*>(spkRowWritten.data()),
                    static_cast<int>(spkRowWritten.size() * sizeof(int16_t))));

        // .spk read-back verification, mirroring the .fet check above.
        if (gotWav && !spkRowWritten.empty()) {
            if (neurosuite::core::fseek64(spkW, static_cast<std::int64_t>(pos0)
                       * static_cast<std::int64_t>(bytesPerSpike), SEEK_SET) == 0) {
                fflush(spkW);
                std::vector<int16_t> rbSpk(spkRowWritten.size(), 0);
                const size_t got = fread(rbSpk.data(), 2,
                                         spkRowWritten.size(), spkW);
                if (got == spkRowWritten.size()) {
                    for (size_t k = 0; k < spkRowWritten.size(); ++k) {
                        if (rbSpk[k] != spkRowWritten[k]) {
                            ++spkReadback;
                            break;
                        }
                    }
                }
            }
        }

        // Per-spike trace for the first nudged spike.
        if (traceFirst && i == 0 && gotWav) {
            // Find detection channel (largest peak-to-peak in the raw window).
            int detCh = 0;
            int bestPp = -1;
            for (int ci = 0; ci < nChan; ++ci) {
                int16_t mn = INT16_MAX, mx = INT16_MIN;
                for (int s = 0; s < nSamp; ++s) {
                    const int16_t v = wav[static_cast<size_t>(ci * nSamp + s)];
                    if (v < mn) mn = v;
                    if (v > mx) mx = v;
                }
                const int pp = static_cast<int>(mx) - static_cast<int>(mn);
                if (pp > bestPp) { bestPp = pp; detCh = ci; }
            }

            QString rawTxt;
            for (int s = 0; s < std::min(nSamp, 12); ++s)
                rawTxt += QString::number(
                    wav[static_cast<size_t>(detCh * nSamp + s)]) + ' ';
            qDebug().noquote() << QString(
                "[nudge-trace] cluster=%1 spike=%2 (file pos %3) "
                "oldTs=%4 newTs=%5 delta=%6 peakSamp0=%7 startSample=%8 detCh=%9")
                .arg(clusterId).arg(i).arg(pos0)
                .arg(static_cast<long long>(oldTs))
                .arg(static_cast<long long>(newTs))
                .arg(deltaSamples)
                .arg(peakSamp0)
                .arg(static_cast<long long>(ts64 - peakSamp0))
                .arg(detCh);
            qDebug().noquote() << QString(
                "[nudge-trace]  raw[detCh,0..11]: %1").arg(rawTxt);

            if (isStderivSpk && spkRowWritten.size()
                >= static_cast<size_t>(nChan * std::min(nSamp, 12))) {
                QString sdTxt;
                for (int s = 0; s < std::min(nSamp, 12); ++s)
                    sdTxt += QString::number(
                        spkRowWritten[static_cast<size_t>(s * nChan + detCh)]) + ' ';
                qDebug().noquote() << QString(
                    "[nudge-trace]  sdWritten[detCh,0..11]: %1").arg(sdTxt);
            }

            if (!fetRowWritten.empty()) {
                const int nShow = std::min(nFeatCols, 8);
                QString oldF, newF, dF;
                for (int c = 0; c < nShow; ++c) {
                    const int64_t o = (c < static_cast<int>(oldFetRow.size()))
                        ? oldFetRow[static_cast<size_t>(c)] : 0;
                    const int64_t n = fetRowWritten[static_cast<size_t>(c)];
                    oldF += QString::number(static_cast<long long>(o)) + ' ';
                    newF += QString::number(static_cast<long long>(n)) + ' ';
                    dF   += QString::number(static_cast<long long>(n - o)) + ' ';
                }
                qDebug().noquote() << QString(
                    "[nudge-trace]  oldFet[0..%1]: %2").arg(nShow-1).arg(oldF);
                qDebug().noquote() << QString(
                    "[nudge-trace]  newFet[0..%1]: %2").arg(nShow-1).arg(newF);
                qDebug().noquote() << QString(
                    "[nudge-trace]  deltaFet[0..%1]: %2").arg(nShow-1).arg(dF);
            }
        }
    }

    fclose(spkW); fclose(resW); fclose(fetW);
    if (filF) fclose(filF);
    SpkMemoryCache::instance().markWritten(ws.spkWork);   // rows rewritten in place

    //Publish the nudge's overlay batch (see the realign's twin above).
    clusteringData->applySpkOverlayBatch(overlayBatch, /*revertible*/ false);
    if (childData) childData->applySpkOverlayBatch(overlayBatch, /*revertible*/ false);
    // These rows were rewritten without a record: the steps that would undo earlier
    // realigns no longer describe the files.
    dropRealignUndo();

    // ── Mean-waveform dump: AFTER pass + write file ────────────────────────
    if (dumpMean) {
        std::vector<double> meanAfter;
        const int64_t nReadAfter = computeMean(meanAfter);

        // Write next to the .spk.pending file with a unique timestamp so
        // repeated nudges produce distinct dump files.
        QFileInfo spkInfo(ws.spkWork);
        const QString outName = QString("nudge-meanwave-c%1-d%2-%3.txt")
            .arg(clusterId).arg(deltaSamples)
            .arg(QDateTime::currentSecsSinceEpoch());
        const QString outPath = spkInfo.dir().absoluteFilePath(outName);

        FILE* fw = fopen(outPath.toLocal8Bit().constData(), "w");
        if (fw) {
            fprintf(fw, "# nudge mean-waveform dump\n");
            fprintf(fw, "# clusterId=%d delta=%d nChan=%d nSamp=%d "
                        "peakSamp0=%d isStderivSpk=%d isStderivFet=%d "
                        "nSpikes=%lld nReadBefore=%lld nReadAfter=%lld\n",
                    clusterId, deltaSamples, nChan, nSamp,
                    peakSamp0,
                    isStderivSpk ? 1 : 0,
                    isStderivFet ? 1 : 0,
                    static_cast<long long>(N),
                    static_cast<long long>(nReadBefore),
                    static_cast<long long>(nReadAfter));
            // Column layout chosen to be trivial to load with numpy:
            //   data = np.loadtxt(path, skiprows=3)   # 4 cols: ch, s, b, a
            fprintf(fw, "ch s before after\n");
            const size_t nb = meanBefore.size();
            const size_t na = meanAfter.size();
            for (int ci = 0; ci < nChan; ++ci) {
                for (int s = 0; s < nSamp; ++s) {
                    const size_t k = static_cast<size_t>(ci * nSamp + s);
                    const double b = (k < nb) ? meanBefore[k] : 0.0;
                    const double a = (k < na) ? meanAfter[k]  : 0.0;
                    fprintf(fw, "%d %d %.6f %.6f\n", ci, s, b, a);
                }
            }
            fclose(fw);
            qDebug().noquote() << QString("[nudge-meanwave] wrote %1 "
                "(N=%2 nReadBefore=%3 nReadAfter=%4)")
                .arg(outPath)
                .arg(N).arg(nReadBefore).arg(nReadAfter);
        } else {
            qWarning().noquote() << QString(
                "[nudge-meanwave] cannot open %1 for writing").arg(outPath);
        }
    }
    // Diagnostic summary.  All "fail" / "shortWrite" / "Readback" counters
    // should be zero under normal operation; non-zero indicates filesystem
    // trouble or a concurrent writer.  The saturation counters reflect the
    // int16 .spk format limit and are expected to be non-zero on clusters
    // containing very-large-amplitude spikes — this is a property of the
    // canonical pipeline (see the boundary-condition comment above), not
    // nudge corruption.
    NS3_DIAG() << "[nudge] cluster=" << clusterId
               << " delta=" << deltaSamples
               << " N=" << N
               << " boundarySkip=" << boundarySkip
               << " spatialClamp=" << spatialClampCount
               << " temporalClamp=" << temporalClampCount
               << " temporalZero=" << temporalZeroCount
               << " (of " << (N * static_cast<int64_t>(nSamp - 1) * nChan)
               << " interior temporal-diff samples)"
               << " fetReadback=" << fetReadback
               << " spkReadback=" << spkReadback;
    if (spkSeekFail || resSeekFail || fetSeekFail
        || shortSpkWrite || shortResWrite || shortFetWrite
        || fetReadback || spkReadback) {
        qWarning() << "[nudge] I/O anomalies cluster=" << clusterId
                   << " spkSeekFail=" << spkSeekFail
                   << " resSeekFail=" << resSeekFail
                   << " fetSeekFail=" << fetSeekFail
                   << " shortSpkWrite=" << shortSpkWrite
                   << " shortResWrite=" << shortResWrite
                   << " shortFetWrite=" << shortFetWrite
                   << " fetReadback=" << fetReadback
                   << " spkReadback=" << spkReadback;
    }

    setModified(true);

    // Surface boundary-skip count to the user.  After the bug-B fix,
    // spikes whose new window crosses a recording boundary stay at their
    // original timestamp rather than being silently desynchronised.  If
    // any spikes were left behind, tell the user via the status bar so
    // they know the cluster wasn't fully translated.
    if (boundarySkip > 0) {
        QString msg = QString(
            "Nudge: cluster %1 — %2 of %3 spike(s) near recording boundary "
            "kept at original timestamp (new window outside .fil range).")
            .arg(clusterLabel(clusterId))
            .arg(static_cast<long long>(boundarySkip))
            .arg(static_cast<long long>(N));
        qInfo().noquote() << "[nudge]" << msg;
        if (auto* sb = app() ? app()->statusBar() : nullptr)
            sb->showMessage(msg, 8000);
    }
    if (extendedCut > 0 || extendedLeft > 0) {
        QString msg = tr("Nudge: cluster %1 — %2 residual spike(s) cut from their extended record (.spkx)")
                          .arg(clusterLabel(clusterId)).arg(static_cast<long long>(extendedCut));
        if (extendedLeft > 0)
            msg += tr("; %1 kept at their time (%2)").arg(static_cast<long long>(extendedLeft))
                       .arg(extUsable ? tr("more than %1 samples from where the record was made").arg(extRecords->margin)
                                      : tr("not in a super-sampled space, or under features of another space than the .spk"));
        qInfo().noquote() << "[nudge]" << msg;
        if (extendedLeft > 0)
            if (auto* sb = app() ? app()->statusBar() : nullptr) sb->showMessage(msg, 8000);
    }

    // Recompute per-dimension min/max so the scatter view world-window
    // axes are correct after feature values have been updated.  The reprojection
    // rewrote VALUES, not membership, so pass featureValuesChanged: a skipped
    // dimension then scans this cluster and widens the bounds its new features
    // may exceed, and a dimension this cluster's old features gave rescans.
    clusteringData->minMaxDimensionCalculation(QList<int>{clusterId},
                                               /*featureValuesChanged=*/ true);

    // Invalidate caches so the next thread launch re-reads from disk/memory.
    invalidateWaveformCache(clusterId);
    invalidateCorrelogramCache(clusterId);

    // The reprojection rewrote this cluster's in-memory .fet rows, so any cached
    // error-matrix probabilities for its spikes are now stale — in the reused
    // columns of the incremental path as well as its own.  Tell the error matrix
    // to treat this cluster as changed (it enters changedIds at the next update,
    // so the incremental path recomputes its spikes' rows instead of reusing the
    // pre-nudge values).  Membership is unchanged, so no merge/renumber signal
    // would otherwise fire for it.
    emit clusterFeaturesReprojected(clusterId);
    // (The signal is the whole view refresh now: every ClusterView's slot
    // re-derives its world from the extrema updated above and redraws,
    // PRESERVING the user's zoom.  The per-view updateDimensions() walk that
    // used to follow was the pre-signal sledgehammer -- a full world reset
    // that also threw away the zoom on every nudge, precisely the window the
    // user is nudging inside.  One refresh per cycle, through one path.)

    // For each view showing this cluster: set REDRAW mode on the scatter
    // (ClusterView) to erase ghost points, then relaunch the WaveformThread
    // and CorrelogramThread against the updated data.
    for (int i = 0; i < viewList->count(); ++i)
        viewList->at(i)->invalidateClusterDisplay(clusterId);

    // Refresh the trace view (if any) so its cluster timestamp markers
    // shift to the new positions on .fil playback.  Without this, the
    // trace would only repaint when something else triggered a redraw
    // — e.g. an open errormatrix's update — making nudge appear to
    // "only work when errormatrix is available".
    KlustersView* activeView =
        app()->activeView();
    for (int i = 0; i < viewList->count(); ++i) {
        KlustersView* v = viewList->at(i);
        v->updateTraceView(electrodeGroupID, clusterColorList,
                           v == activeView);
    }

    // Not undoable: the nudge rewrites timestamps/waveforms in place and
    // pushes NO Data-undo entry, so the ring must not pair it with one.
    logAfterNotUndoable(QList<int>{ clusterId });

    recordMovedRows(nudgeMoved);     // before the bump: the rows moved from here
    ++spikeTimesGeneration;          // synced feature spaces are now stale
    // ... except the one just written: its working copy IS the new times.
    if (!ws.isOrigin) syncedGeneration.insert(ws.fetCommitted, spikeTimesGeneration.load());
    // The nudged rows were re-cut: the corrected collision rows are rebuilt from the new records,
    // once the nudging has stopped (the idle poll) -- not at every step of a held key; or, with the
    // preference, the moved rows keep their fitted partner.
    collisionRowsMoved();
    return true;
}


// ─────────────────────────────────────────────────────────────────────────────
// KlustersDoc::rawRecordingPath / spikeCutSpecFor
//
// The .fil (else .dat) of the session, and how to cut a .spk of a given method
// out of it: window geometry plus, for a stderiv .spk, the spatial order from
// the .spk's own basis (or @p fallbackBasis) and the session's custom pattern
// when the token allows it.  One determination for the full re-extraction and
// the incremental follow, so both write the same bytes the extractor would.
// ─────────────────────────────────────────────────────────────────────────────
QString KlustersDoc::rawRecordingPath() const
{
    const QString stem = sessionBase();                 // session-wide: the session directory (databank.hpp)
    const QString fil  = stem + QStringLiteral(".fil");
    return QFileInfo::exists(fil) ? fil : stem + QStringLiteral(".dat");
}

neurosuite::core::Interp KlustersDoc::supersampleInterpFor(const QString& spkPath, const QString& spkMethod, int factor,
                                                           const neurosuite::core::PcaBasis* fallbackBasis)
{
    using neurosuite::core::Interp;
    if (factor <= 1 || !clusteringData) return supersampleInterp;
    const auto hit = supersampleInterpCache.constFind(spkPath);
    if (hit != supersampleInterpCache.constEnd()) return static_cast<Interp>(hit.value());
    const QString filPath = rawRecordingPath();
    FILE* filF = std::fopen(filPath.toLocal8Bit().constData(), "rb");
    if (!filF) return supersampleInterp;
    const int nChan = clusteringData->nbOfChannels();
    const int totalNbChan = clusteringData->getTotalNbChannels();
    const int64_t totalSamples = static_cast<int64_t>(QFileInfo(filPath).size()) / (static_cast<int64_t>(sizeof(short)) * totalNbChan);
    const int64_t N = static_cast<int64_t>(clusteringData->totalNbOfSpikes());
    const int timeDim = clusteringData->timeDimension();
    SpikeCutSpec cut; QString logS; QTextStream log(&logS);
    cut.window.applyTransform = methodIsStderiv(spkMethod);
    cut.window.supersample = factor;
    spikeCutSpecFor(spkMethod, fallbackBasis, cut, log);
    const int nSampU = cut.window.outSamples();
    const size_t elems = static_cast<size_t>(nChan) * static_cast<size_t>(nSampU);
    const qint64 rowBytes = static_cast<qint64>(elems * sizeof(int16_t));
    QFile spk(spkPath);
    if (!spk.open(QIODevice::ReadOnly) || spk.size() != static_cast<qint64>(N) * rowBytes) { std::fclose(filF); return supersampleInterp; }
    // the phases: the shown space's column when this is its file, else the tick .res on disk
    const int phaseCol = (spkPath == activeSpkPath) ? supersamplePhaseColumn() : -1;
    const std::vector<int64_t> ticks = phaseCol >= 0 ? std::vector<int64_t>{} : sharedTicksOnDisk(factor);
    const int64_t nCheck = std::min<int64_t>(N, 12);
    std::vector<int16_t> stored(elems), cm(elems);
    const Interp order[3] = { supersampleInterp,
                              supersampleInterp == Interp::SmoothSpline ? Interp::CubicSpline : Interp::SmoothSpline,
                              supersampleInterp == Interp::Lanczos3 ? Interp::CubicSpline : Interp::Lanczos3 };
    Interp best = supersampleInterp; bool found = false;
    for (int oi = 0; oi < 3 && !found; ++oi) {
        if (oi == 2 && order[2] == order[1]) break;
        cut.window.interp = order[oi];
        bool all = true; int tested = 0;
        for (int64_t k = 0; k < nCheck && all; ++k) {
            const int64_t i = k * N / nCheck;
            const int64_t t = static_cast<int64_t>(clusteringData->featureValue(static_cast<dataType>(i + 1), timeDim));
            int phase = 0;
            if (phaseCol >= 0) phase = static_cast<int>(clusteringData->featureValue(static_cast<dataType>(i + 1), phaseCol + 1));
            else if (static_cast<int64_t>(ticks.size()) == N && ticks[static_cast<size_t>(i)] / factor == t)
                phase = static_cast<int>(ticks[static_cast<size_t>(i)] - t * factor);
            if (!spk.seek(i * rowBytes) || spk.read(reinterpret_cast<char*>(stored.data()), rowBytes) != rowBytes) { all = false; break; }
            if (!recutWindowCM(filF, totalSamples, t - static_cast<int64_t>(cut.window.peakSample), phase, cut.window, cm.data()))
                continue;                                     // outside the recording: not a vote
            ++tested;
            for (int s = 0; s < nSampU && all; ++s)
                for (int ci = 0; ci < nChan && all; ++ci)
                    if (stored[static_cast<size_t>(s) * nChan + ci] != cm[static_cast<size_t>(ci) * nSampU + s]) all = false;
        }
        if (all && tested > 0) { best = order[oi]; found = true; }
    }
    std::fclose(filF);
    if (found) {
        supersampleInterpCache.insert(spkPath, static_cast<int>(best));
        if (best != supersampleInterp)
            qInfo().noquote() << "[supersample]" << QFileInfo(spkPath).fileName() << "was built with the"
                       << neurosuite::core::interpName(best) << "interpolator (the preference says"
                       << neurosuite::core::interpName(supersampleInterp) << "): re-cut with it";
    }
    return found ? best : supersampleInterp;
}

void KlustersDoc::spikeCutSpecFor(const QString& spkMethod,
                                  const neurosuite::core::PcaBasis* fallbackBasis,
                                  SpikeCutSpec& cut, QTextStream& log) const
{
    const int     nChan       = clusteringData->nbOfChannels();
    const int     totalNbChan = clusteringData->getTotalNbChannels();
    const QString grpId       = currentElectrodeGroupID();
    cut.groupChannels = clusteringData->getCurrentChannels();
    cut.window = neurosuite::core::SpikeWindowSpec{};
    // The group's own geometry: a super-sampled target (_U<factor>) is cut at the
    // recording's sampling and interpolated by the kernel, whatever space is shown.
    cut.window.nSamp           = clusteringData->baseNbSamplesPerWaveform();
    cut.window.peakSample      = clusteringData->basePeakSampleIndex() - 1;   // 0-based
    cut.window.supersample     = std::max(1, neurosuite::custody::supersampleOf(spkMethod.toStdString()));
    cut.window.interp          = supersampleInterp;
    cut.window.totalNbChannels = totalNbChan;
    cut.window.nChan           = nChan;
    cut.window.applyTransform  = methodIsStderiv(spkMethod);
    cut.window.order           = neurosuite::core::SdiffOrder::AllPairs;
    cut.partner.clear(); cut.setOff.clear(); cut.setMem.clear(); cut.expr = {};
    if (cut.window.applyTransform) {
        // Resolve the basis at the .spk's OWN token (stderiv_C4, ...), not a
        // hardcoded "stderiv" which would miss a suffixed basis entirely.
        const QString pcaPath = resolveFeature(documentDirectory() + QLatin1Char('/')
                                                   + documentBaseName(),
                                               QStringLiteral("pca"), grpId, spkMethod);
        neurosuite::core::PcaBasis pca;
        if (QFileInfo::exists(pcaPath)
            && neurosuite::core::loadPca(pcaPath.toStdString(), pca)
            && neurosuite::core::hasTemporalDiff(pca.method))
            cut.window.order = neurosuite::core::spatialOrder(pca.method);
        else if (fallbackBasis && neurosuite::core::hasTemporalDiff(fallbackBasis->method))
            cut.window.order = neurosuite::core::spatialOrder(fallbackBasis->method);  // e.g. only a _D basis
        else
            log << "re-extract: no basis for " << spkMethod
                << "; using the all-pairs spatial derivative\n";
        // The .spk's token says whether the session pattern applies.
        const SdiffPattern sp = sdiffPatternForMethod(parameterFile, grpId, nChan,
                                                      totalNbChan, spkMethod);
        if (sp.applied) {
            cut.partner = sp.partner; cut.setOff = sp.setOff; cut.setMem = sp.setMem;
            cut.expr = sp.expr;
            cut.window.order = sp.order;
        } else if (!sp.problem.isEmpty()) {
            log << "re-extract: group " << grpId << " sdiffPairs '" << sp.spec
                << "': " << sp.problem << "; using all-pairs\n";
        }
    }
    // The spec points into this object's own vectors: set the pointers last.
    cut.window.groupChannels = cut.groupChannels.data();
    cut.window.partner = cut.partner.empty() ? nullptr : cut.partner.data();
    cut.window.setOff  = cut.setOff.empty()  ? nullptr : cut.setOff.data();
    cut.window.setMem  = cut.setMem.empty()  ? nullptr : cut.setMem.data();
    cut.window.expr    = cut.expr.empty()    ? nullptr : &cut.expr;

    // Seed convention: follow the session's existing .spk of this method (see
    // detectSpkSeeding), judged from its first spikes, so re-cut windows match
    // the file and the basis fit on it.  No file or no decision: the current
    // extractor's convention (seeded from the previous sample).
    // A super-sampled .spk's sample 0 is an interpolated tick: the seed test below
    // (raw sample 0 recomputed both ways) does not apply; such files are written
    // by Klusters, seeded from the tick before the window.
    if (cut.window.applyTransform && cut.window.supersample == 1) {
        const QString spkPath = resolveFeature(documentDirectory() + QLatin1Char('/')
                                                   + documentBaseName(),
                                               QStringLiteral("spk"), grpId, spkMethod);
        QFile spkFile(spkPath);
        if (spkFile.open(QIODevice::ReadOnly)) {
            const int nSamp = cut.window.nSamp;
            const qint64 rowBytes = static_cast<qint64>(nChan) * nSamp
                                  * static_cast<qint64>(sizeof(int16_t));
            const int64_t nCheck = std::min<int64_t>(
                256, std::min<int64_t>(static_cast<int64_t>(clusteringData->totalNbOfSpikes()),
                                       rowBytes > 0 ? spkFile.size() / rowBytes : 0));
            std::vector<int16_t> s0(static_cast<size_t>(nCheck) * static_cast<size_t>(nChan));
            for (int64_t i = 0; i < nCheck; ++i)
                // reinterpret_cast: raw int16 sample-major rows; sample 0 comes first.
                if (!spkFile.seek(i * rowBytes)
                    || spkFile.read(reinterpret_cast<char*>(s0.data() + i * nChan),
                                    nChan * static_cast<qint64>(sizeof(int16_t)))
                       != nChan * static_cast<qint64>(sizeof(int16_t)))
                    break;
            const int timeDim = clusteringData->timeDimension();
            const auto conv = detectSpkSeeding(
                rawRecordingPath(), totalNbChan, cut.groupChannels, nSamp,
                cut.window.peakSample, cut.window.order,
                cut.window.partner, cut.window.setOff, cut.window.setMem, cut.window.expr, nCheck,
                [&](int64_t i) {
                    return static_cast<int64_t>(clusteringData->featureValue(i + 1, timeDim)); },
                [&](int64_t i, int ci) {
                    return s0[static_cast<size_t>(i) * static_cast<size_t>(nChan)
                              + static_cast<size_t>(ci)]; });
            cut.window.seedFromPrevious = (conv != neurosuite::core::StderivSeeding::Zero);
            if (conv == neurosuite::core::StderivSeeding::Zero)
                log << "re-extract: " << QFileInfo(spkPath).fileName()
                    << " was written by the older extractor (seed 0); re-cut windows follow it\n";
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// KlustersDoc::reextractAllSpikesFromFil
//
// Full rebuild of the current group's .spk from the raw .fil/.dat at every
// spike's current .res/.fet timestamp.  Reuses the realign read→transform→write
// pattern: read the peak-aligned window (sample-major on disk), gather the group
// channels channel-major, apply the .spk's spatial transform, transpose back to
// sample-major, write.  A "standard" .spk is raw (no transform); a "stderiv" .spk
// uses the spatial order carried by the PCAE basis, overridden to the custom
// per-channel operator when the session carries an sdiffPairs pattern (same rule
// as realignSpikes / nudgeClusterTimestamps) -- unless the .spk's token names a
// plain order ("_S<n>"), which the pattern must not override.  Writes a temp file + rename so a
// crash can never leave a half-written .spk.
// ─────────────────────────────────────────────────────────────────────────────
bool KlustersDoc::reextractAllSpikesFromFil(const QString& targetSpkPath, QString& logOut,
                                             const neurosuite::core::PcaBasis* fallbackBasis,
                                             const std::vector<int8_t>* phases)
{
    logOut.clear();
    if (!clusteringData) return false;
    QTextStream log(&logOut);

    const int     nChan       = clusteringData->nbOfChannels();
    const int     nSamp       = clusteringData->baseNbSamplesPerWaveform();   // the recording's; the target's factor scales it below
    const int     totalNbChan = clusteringData->getTotalNbChannels();
    const int     timeDim     = clusteringData->timeDimension();
    const QList<int>& groupChannels = clusteringData->getCurrentChannels();
    const int64_t nSpikes     = static_cast<int64_t>(clusteringData->totalNbOfSpikes());
    if (nChan < 1 || nSamp < 1 || totalNbChan < 1 || nSpikes < 1
        || groupChannels.size() < nChan) {
        log << "re-extract: nothing to do (empty / inconsistent group)";
        return false;
    }

    // Only the two waveform storages we can reproduce byte-for-byte (super-sampled
    // or not: standard_U4 is the raw cut interpolated, stderiv_C5_U4 the transform
    // of it).
    const QString spkMethod = featureMethod(targetSpkPath);
    const bool spkIsStderiv  = methodIsStderiv(spkMethod);
    const auto  spkSpec      = neurosuite::custody::parseMethodToken(spkMethod.toStdString());
    const bool spkIsStandard = (spkSpec.family == "standard" && spkSpec.kind == '\0' && spkSpec.lag == 0);
    if (!spkIsStderiv && !spkIsStandard) {
        log << "re-extract: unsupported .spk method '" << spkMethod
            << "' — .spk left unchanged";
        return false;
    }

    const QString filPath = rawRecordingPath();
    FILE* filF = std::fopen(filPath.toLocal8Bit().constData(), "rb");
    if (!filF) { log << "re-extract: cannot open raw file " << filPath; return false; }

    // Window cutting and the .spk's own transform (shared with the follow).
    SpikeCutSpec cut;
    spikeCutSpecFor(spkMethod, fallbackBasis, cut, log);
    if (cut.window.supersample > 1 && phases && static_cast<int64_t>(phases->size()) == nSpikes)
        cut.window.phaseTicks = phases->data();      // each spike's sub-sample phase (the space's own column)
    if (cut.window.supersample > 1) {
        // A sync of an existing super-sampled space keeps the interpolator the file
        // was built with; a new space (no committed file yet) takes the preference.
        const QString committed = QString::fromStdString(neurosuite::custody::stripWorkingSuffix(targetSpkPath.toStdString()));
        if (QFileInfo::exists(committed))
            cut.window.interp = supersampleInterpFor(committed, spkMethod, cut.window.supersample, fallbackBasis);
    }

    // The rows the recording does not hold (a residual spike's: a window less another
    // unit's spike) are cut from their extended record (formats/spkx.md), not from the
    // recording; one more than its margin from where it was made keeps the row it has.
    // A super-sampled space is not cut from it: with such rows the .spk is left as it is.
    const std::shared_ptr<const neurofileio::SpkxFile> ext = extendedRecords(spkMethod);
    if (ext && cut.window.supersample > 1) {
        std::fclose(filF);
        log << "re-extract: " << ext->rows.size() << " row(s) of " << QFileInfo(targetSpkPath).fileName()
            << " are not in the recording (residual spikes) and a super-sampled space is not cut from"
               " their extended record — .spk left unchanged";
        return false;
    }
    if (!ext) {
        // Another space's .spkx names this stage's residual rows: this space has none, so
        // they are cut from the recording here -- which holds the collision, not the residual.
        const QFileInfo any(spkxPathFor(QStringLiteral("*")));
        const QStringList others = QDir(any.absolutePath()).entryList(QStringList{ any.fileName() }, QDir::Files);
        if (!others.isEmpty())
            log << "re-extract: WARNING the stage has residual spikes (" << others.join(QStringLiteral(", "))
                << ") but no extended records in " << spkMethod << ": their rows here are cut from the recording\n";
    }
    // (a row kept as it is is read from the target, or, for a sync's new copy, from the
    // committed file it stands for)
    FILE* keptFrom = nullptr;
    if (ext) {
        const qint64 want = static_cast<qint64>(nSpikes) * nChan * cut.window.outSamples() * 2;
        for (const QString& from : { targetSpkPath, QString::fromStdString(neurosuite::custody::stripWorkingSuffix(targetSpkPath.toStdString())) })
            if (!keptFrom && QFileInfo(from).size() == want) keptFrom = std::fopen(from.toLocal8Bit().constData(), "rb");
    }

    const QString tmpPath = targetSpkPath + QStringLiteral(".reextract.tmp");
    FILE* out = std::fopen(tmpPath.toLocal8Bit().constData(), "wb");
    if (!out) {
        std::fclose(filF);
        if (keptFrom) std::fclose(keptFrom);
        log << "re-extract: cannot open temp file " << tmpPath;
        return false;
    }

    const int spkElems = nChan * cut.window.outSamples();
    int64_t written = 0, outOfRange = 0, fromExtended = 0, keptExtended = 0;
    bool writeErr = false;
    std::vector<int16_t> extRow(static_cast<size_t>(spkElems));

    // Cutting windows out of the .fil is shared with the extractor engines
    // (spike_extract.hpp): one implementation, so a session re-extracted here is
    // byte-identical to what ndm_extractspikes wrote.  It also streams the file with
    // a forward cursor instead of a seek+read per spike -- spike times are ordered,
    // so the scattered reads were never necessary.
    neurosuite::core::extractSpikeWindows(
        filF, nSpikes, cut.window,
        // featureValue is 1-based over spikes; the primitive indexes from 0.
        [&](int64_t i) {
            return static_cast<int64_t>(clusteringData->featureValue(i + 1, timeDim));
        },
        [&](int64_t i, const int16_t* rowData) {
            if (writeErr) return;
            if (ext) {
                const int64_t t = static_cast<int64_t>(clusteringData->featureValue(i + 1, timeDim));
                const spkxcut::Cut c = spkxcut::cutSampleMajor(ext.get(), i, t, extRow.data());
                bool kept = false;
                if (c == spkxcut::Cut::Beyond) {
                    // the row as it is now
                    kept = keptFrom && neurosuite::core::fseek64(keptFrom, i * static_cast<int64_t>(spkElems) * 2, SEEK_SET) == 0
                        && std::fread(extRow.data(), sizeof(int16_t), extRow.size(), keptFrom) == extRow.size();
                    if (!kept) { writeErr = true; return; }
                    ++keptExtended;
                }
                if (c == spkxcut::Cut::Done) ++fromExtended;
                if (c != spkxcut::Cut::None) rowData = extRow.data();
            }
            if (std::fwrite(rowData, sizeof(int16_t),
                            static_cast<size_t>(spkElems), out)
                != static_cast<size_t>(spkElems))
                writeErr = true;
            else
                ++written;
        },
        &outOfRange);

    std::fclose(filF);
    if (keptFrom) std::fclose(keptFrom);
    if (std::fclose(out) != 0) writeErr = true;

    if (writeErr) {
        QFile::remove(tmpPath);
        log << "re-extract: write error after " << written
            << " spikes; .spk left unchanged";
        return false;
    }

    // Atomically replace the target .spk.  replaceFile overwrites in place on a
    // single filesystem (tmp is a sibling of the target), so a failure leaves the
    // original .spk untouched rather than deleting it first.  (std::rename
    // would refuse an existing target on Windows.)
    if (!neurosuite::core::replaceFile(tmpPath.toLocal8Bit().constData(),
                                       targetSpkPath.toLocal8Bit().constData())) {
        QFile::remove(tmpPath);
        log << "re-extract: could not install rebuilt .spk over " << targetSpkPath
            << " (original left in place)";
        return false;
    }

    log << "re-extracted " << (written - outOfRange) << " / " << nSpikes
        << " spikes (" << spkMethod
        << (cut.window.supersample > 1 ? QStringLiteral(", super-sampled x%1 by %2").arg(cut.window.supersample)
                                              .arg(QLatin1String(neurosuite::core::interpName(cut.window.interp)))
                                       : QString())
        << ") from " << filPath;
    if (outOfRange)
        log << "; " << outOfRange << " window(s) out of range → zeroed";
    if (fromExtended || keptExtended)
        log << "; " << fromExtended << " residual spike(s) from their extended record (.spkx)"
            << (keptExtended ? QStringLiteral(", %1 kept as they were (more than %2 samples from it)").arg(keptExtended).arg(ext->margin)
                             : QString());
    return true;
}
