/***************************************************************************
 * driftmatrixthread.cpp — see driftmatrixthread.h.
 *
 * The mean-waveform pass mirrors TemplateMatrixThread::run() (shared .spk
 * reader tmReadSpikeFloat, one FILE* per cluster, OpenMP over clusters).  The
 * matrix pass uses the pure kernels in driftmatrixkernel.h.
 *
 * Copyright (C) 2026 neurosuite-3 contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 ***************************************************************************/
#include "driftmatrixthread.h"
#include "threadhandoff.h"

#include <functional>
#include "driftmatrixkernel.h"
#include "channelmask.h"
#include "templatematrixthread.h"   // tmReadSpikeFloat (shared .spk reader)
#include "sortabletable.h"

#include <QApplication>
#include <QThreadPool>
#include <QMutexLocker>
#include <algorithm>
#include <cstdio>
#include <cstdint>

#ifdef _OPENMP
#include <omp.h>
#endif

DriftMatrixThread::DriftMatrixThread(QObject& view, Data& d, std::vector<float> chanDepths,
                                     float deltaUm,
                                     const std::shared_ptr<KlustersJobToken>& viewToken,
                                     QList<int> sel, QList<int> clusterScope)
    : target(view), data(d), depths(std::move(chanDepths)),
      initialDeltaUm(deltaUm), token(viewToken),
      snapshot(d.currentSnapshot()), scores(nullptr),
      selection(std::move(sel)),
      activeClusters(std::move(clusterScope))
{
    setAutoDelete(true);
    //The creation of the job launches the request, as the old thread's
    //constructor did with start().
    jobGeneration = token->generation.load(std::memory_order_acquire);
    token->active.fetch_add(1, std::memory_order_acq_rel);
    KlustersJobPool::start(this, KlustersJobPool::BatchPriority);   // full matrix compute
}

void DriftMatrixThread::post(QEvent* event)
{
    // Fence against view destruction: ~DriftMatrixView sets viewDead under
    // the same mutex, so while we hold it and viewDead is false the target is
    // a valid event receiver.  A refused event deletes itself — and with it
    // the matrix it owns.
    QMutexLocker lock(&token->postMutex);
    if (token->viewDead) {
        delete event;
        return;
    }
    threadhandoff::post(&target, event);
}

void DriftMatrixThread::run()
{
    process();
    //Retire: this must be the last touch of any shared state (Data above
    //all).  The synchronous quiesce in stopRunningThreadsSync() and the
    //document-close pool drain treat active == 0 as "no job is inside a
    //Data call anymore".
    token->active.fetch_sub(1, std::memory_order_acq_rel);
}

void DriftMatrixThread::process()
{
    auto postDone = [this]() {
        post(new DriftMatrixEvent(*this));
    };

    if (cancelled()) { postDone(); return; }

    // ── 1. Cluster list ──────────────────────────────────────────────────
    {
        const QList<dataType> allIds = snapshot->clusterIds();
        if (!activeClusters.isEmpty()) {
            // Scoped: build the list DIRECTLY as [noise, children...] rather than
            // building every cluster and filtering after.  The matrix is sized from
            // this list, so what goes in it is the matrix -- a parent with 7
            // children gives 8x8.
            //
            // Noise is kept and artifact is not, matching the unscoped build below.
            // Noise earns its row: comparing a child against it is how spikes get
            // judged and moved back out, so it is a destination the curator uses.
            // Artifact has no waveform, so its row would be empty in every one of
            // these three views, which compare templates.
            //
            // Noise is included regardless of spike count so the shape does not
            // change under the user as the bin empties and fills; children still
            // need spikes, since a child with none has nothing to compare.
            for (dataType id : allIds)
                if (id == ClusterId::Noise) clusterList.append(static_cast<int>(id));
            for (int id : activeClusters)
                if (id > 1 && snapshot->nbOfSpikes(id) > 0) clusterList.append(id);
        } else {
            // Reserved chunk clusters (the chunks a fiber-kit chunk run left unsorted)
            // are not units: they take no part in any matrix.  (The scoped list above
            // holds children; resolveMatrixScope already left out a reserved parent's.)
            for (dataType id : allIds)
                if (id >= 1 && !isReservedClusterId(id) && snapshot->nbOfSpikes(id) > 0)
                    clusterList.append(static_cast<int>(id));
        }
        std::sort(clusterList.begin(), clusterList.end());
    }

    const int nClusters = clusterList.size();
    if (nClusters < 2) { postDone(); return; }

    const int nChan    = data.nbOfChannels();
    const int nSamp    = data.nbSamplesPerWaveform();
    const int nPts     = nChan * nSamp;
    const int maxShift = std::max(1, nSamp / 4);
    nChanCached = nChan; nSampCached = nSamp; maxShiftCached = maxShift;

    const QString spkPath = data.getSpkFileName();
    if (spkPath.isEmpty() || nPts <= 0) { postDone(); return; }

    depthsValid = (static_cast<int>(depths.size()) == nChan);

    // ── 2. Pre-fetch spike file indices (serial, mutex-safe) ────────────────
    std::vector<std::vector<int>> allFileIdx(static_cast<size_t>(nClusters));
    for (int ci = 0; ci < nClusters; ++ci) {
        if (cancelled()) { postDone(); return; }
        SortableTable posTable;
        if (!snapshot->spikePositions(clusterList[ci], posTable)) continue;
        const long nSpk = static_cast<long>(snapshot->nbOfSpikes(clusterList[ci]));
        allFileIdx[static_cast<size_t>(ci)].reserve(static_cast<size_t>(nSpk));
        for (long s = 0; s < nSpk; ++s)
            allFileIdx[static_cast<size_t>(ci)].push_back(
                static_cast<int>(posTable(1, s + 1)) - 1);
    }
    if (cancelled()) { postDone(); return; }

    // ── 3. Parallel mean waveforms — one FILE* per cluster ──────────────────
    meanWav.assign(static_cast<size_t>(nClusters),
                   std::vector<float>(static_cast<size_t>(nPts), 0.0f));

    const Data::ClusteringSnapshot& snap = *snapshot;   // this epoch's bytes (overlay + pinned descriptor)

#if defined(_MSC_VER) && !defined(__clang__)
// MSVC (OpenMP 2.0) rejects data members in data-sharing clauses (C3028).
// Without the clauses everything is shared: the members as before, and the
// const locals the other branch copies per thread, which are only read.
#pragma omp parallel for schedule(dynamic,1)
#else
#pragma omp parallel for schedule(dynamic,1) default(none) \
    shared(meanWav, allFileIdx, snap) \
    firstprivate(nClusters, nPts, nChan, nSamp)
#endif
    for (int ci = 0; ci < nClusters; ++ci) {
        if (cancelled()) continue;

        const auto& fidx = allFileIdx[static_cast<size_t>(ci)];
        const long  nSpk = static_cast<long>(fidx.size());
        if (nSpk == 0) continue;

        std::vector<double>  acc(static_cast<size_t>(nPts), 0.0);
        std::vector<int16_t> raw;
        std::vector<float>   sp;
        long valid = 0;

        for (long s = 0; s < nSpk; ++s) {
            if (cancelled()) break;
            if (!tmReadSpikeFloat(snap, fidx[static_cast<size_t>(s)],
                                  nChan, nSamp, raw, sp))
                continue;
            for (int p = 0; p < nPts; ++p)
                acc[static_cast<size_t>(p)] += sp[static_cast<size_t>(p)];
            ++valid;
        }

        if (valid > 0)
            for (int p = 0; p < nPts; ++p)
                meanWav[static_cast<size_t>(ci)][static_cast<size_t>(p)] =
                    static_cast<float>(acc[static_cast<size_t>(p)] / valid);
    }
    if (cancelled()) { postDone(); return; }

    // ── 3b. Restrict to the selected channels ──────────────────────────────
    // Applied AFTER the means are built: the .spk read is the expensive part and
    // is identical either way, so masking here costs a memcpy.  Channels are
    // compacted out rather than zeroed — see channelmask.h.  Depths are
    // compacted in step so the drift shift still interpolates on the right
    // geometry (on a sparse selection that interpolation is necessarily
    // coarser, which is inherent to asking for fewer channels).
    // nChan stays the FILE's channel count (the .spk read above depends on it);
    // effChan is what the maths below sees.
    int effChan = nChan;
    {
        std::vector<int> sel;
        sel.reserve(static_cast<size_t>(selection.size()));
        for (int c : selection) sel.push_back(c);
        const std::vector<int> keep = cmResolveMask(sel, nChan);
        if (!keep.empty()) {
            std::vector<float> tmp;
            for (auto& m : meanWav) {
                cmCompactChannels(m, nChan, nSamp, keep, tmp);
                m.swap(tmp);
            }
            std::vector<float> dTmp;
            cmCompactPerChannel(depths, keep, dTmp);
            depths.swap(dTmp);
            effChan     = static_cast<int>(keep.size());
            nChanCached = effChan;
            depthsValid = (static_cast<int>(depths.size()) == effChan);
        }
    }

    // ── 4. Initial drift-shifted xcorr matrix (view recomputes on slider) ───
    scores = new Array<double>();
    scores->setSize(nClusters, nClusters);

    // Both branches poll the cancellation test per ROW.  Neither used to, so
    // a stop request set a flag nothing read and the whole O(clusters^2) ran
    // to completion regardless -- which is what made the next edit's
    // stopAllViewThreads() block the GUI thread in wait() for minutes.
    const std::function<bool()> stopPoll = [this]{
        return cancelled();
    };

    if (depthsValid) {
        dmComputeDriftMatrix(meanWav, depths, effChan, nSamp, maxShift,
                             initialDeltaUm, *scores, stopPoll);
    } else {
        // No usable geometry: plain unshifted mean xcorr so the view still
        // shows something (the slider will be disabled by the view).
        //
        // Parallelised to match the geometry branch above.  Row i writes only
        // row i+1 and its mirror column, and dmNormXcorr is a pure read of two
        // mean waveforms, so the rows are independent and the result is
        // order-independent.  This branch is the one a session without probe
        // geometry always takes, and it was the ONLY serial O(clusters^2) left
        // in the matrix code -- one core, minutes, at 8736 clusters.
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic)
#endif
        for (int i = 0; i < nClusters; ++i) {
            if (stopPoll()) continue;            // OpenMP: skip, cannot break
            (*scores)(i + 1, i + 1) = 1.0;
            for (int j = i + 1; j < nClusters; ++j) {
                const float s = dmNormXcorr(meanWav[static_cast<size_t>(i)],
                                            meanWav[static_cast<size_t>(j)], maxShift);
                (*scores)(i + 1, j + 1) = s;
                (*scores)(j + 1, i + 1) = s;
            }
        }
    }

    // A cancelled run leaves the matrix partially filled.  Publishing it would
    // paint rows of zeros as though they were real correlations, so drop it and
    // let the view reject the result on a null matrix -- the same contract
    // the early-outs above already rely on.
    if (cancelled()) {
        delete scores;
        scores = nullptr;
    }

    postDone();
}
