// klustersdoc_watershed.cpp — KlustersDoc 2D density-watershed cluster split.
//
// Part of the klustersdoc.cpp decomposition: this translation unit implements
// watershedSelectedClusters — runs a 2D density watershed (core watershed2d.hpp) on the
// selected clusters using the active scatter view's X/Y feature dimensions, turning
// each basin into a new cluster and dissolving the sources.  Declarations remain in
// klustersdoc.h (which also includes core watershed2d.hpp for the Config/Result types in the
// signature); mechanical relocation, no logic change.  The realign-style include for
// watershed2d.hpp travels with this TU via the shared preamble; the block uses no
// custody helpers, core PCA headers, or nbUndo.
//
#include <algorithm>
#include <functional>
#include <numeric>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cerrno>          // patch63 — saveDocument errno diagnostics
#include <cstring>         // patch63 — strerror
#include <vector>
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

#include <QEvent>
#include <QMessageBox>
#include <QDebug>
#include <QAction>
#include <QUrl>
#include <QRegularExpression>
#include <QTextStream>

// application specific includes
#include "processwidget.h"
#include "clustercolor.h"
#include "klusters.h"
#include "klustersdoc.h"
#include "configuration.h"
#include "klustersview.h"
#include <neurosuite/core/watershed2d.hpp>
#include "clusterview.h"
#include "klustersdoc.h"
#include "clusterpalette.h"
#include "types.h"
#include "parameteryamlmodifier.h"
#include <neurosuite/core/dipsplit.hpp>
#include "parameteryamlreader.h"
#include "clusteruserinformation.h"

//C, C++ include files
//#define _LARGEFILE_SOURCE already defined in /usr/include/features.h
#define _FILE_OFFSET_BITS 64
#include <stdio.h>
#include <math.h>
#include <climits>


#include <neurosuite/core/neurofileio.h>  // variant-aware input resolution
#include <neurosuite/core/custody.hpp>     // shared chain-of-custody policy

// ---------------------------------------------------------------------------
// KlustersDoc::watershedSelectedClusters
//
// Run a 2D density watershed on the *selected* clusters in the palette,
// using the active scatter view's X/Y feature dimensions.  Each watershed
// basin becomes a new cluster; the source clusters are dissolved (their
// spikes redistributed across new clusters or, if some spikes fell on
// watershed lines / below density threshold, into a small residual that
// stays in the source).
//
// Returns the number of new clusters created (0 on failure / no basins).
// ---------------------------------------------------------------------------
int KlustersDoc::watershedSelectedClusters(const QList<int>& selectedClusters,
                                           const neurosuite::watershed2d::Config& cfg)
{
    KlustersView* activeView = app()->activeView();
    if (!activeView) return 0;

    const int dimX = activeView->abscissaDimension();
    const int dimY = activeView->ordinateDimension();
    QList<int>  inputs = selectedClusters;
    if (inputs.isEmpty()) return 0;

    // Drop 0 / 1 from input — we never reassign artifact / noise spikes.
    inputs.removeAll(0);
    inputs.removeAll(1);
    if (inputs.isEmpty()) return 0;

    // ── Collect the (x, y) coordinates and matching feature-row indices
    // ── for every spike in the input clusters.
    std::vector<double> xs;
    std::vector<double> ys;
    std::vector<dataType> rowIdxs;
    {
        size_t totalEst = 0;
        for (int cid : inputs) totalEst += clusteringData->nbOfSpikes(cid);
        xs.reserve(totalEst);
        ys.reserve(totalEst);
        rowIdxs.reserve(totalEst);
    }
    for (int cid : inputs) {
        SortableTable subset;
        if (!clusteringData->spikePositions(cid, subset)) continue;
        const dataType n = subset.nbOfColumns();
        for (dataType i = 1; i <= n; ++i) {
            const dataType row = subset(1, i);
            xs.push_back(static_cast<double>(clusteringData->featureValue(row, dimX)));
            ys.push_back(static_cast<double>(clusteringData->featureValue(row, dimY)));
            rowIdxs.push_back(row);
        }
    }
    if (xs.size() < 50) return 0;     // not enough points to cluster

    // ── Run watershed.  Caller-supplied config is taken as-is, but if
    // ── the caller left minPeakHeight / minBasinSize at sentinel 0
    // ── values we auto-tune them from the data size.
    neurosuite::watershed2d::Config c = cfg;
    if (c.minPeakHeight <= 0)
        c.minPeakHeight = std::max(3, static_cast<int>(xs.size() / 2000));
    if (c.minBasinSize <= 0)
        c.minBasinSize  = std::max(20, static_cast<int>(xs.size() / 500));

    neurosuite::watershed2d::Result res = neurosuite::watershed2d::run(xs, ys, c);
    if (!res.ok || res.numBasins == 0) return 0;
    if (res.numBasins == 1) {
        // Watershed returns just one basin: pointless to "split" — bail.
        return 0;
    }

    // ── Build feature-row -> basin map.  Unlabeled spikes (label 0)
    // ── must still get a label so integrateBasinLabeling's "every
    // ── source spike has a basin" contract holds — assign them all
    // ── to basin (numBasins+1), which becomes the residual cluster
    // ── after the renumber.  This way the residual is its own
    // ── tail-positioned cluster rather than being left in the source.
    QHash<dataType, int> rowToBasin;
    rowToBasin.reserve(static_cast<int>(rowIdxs.size()));
    const int residualBasin = res.numBasins + 1;
    bool sawResidual = false;
    int residualCount = 0;
    // Per-basin spike counts (basin label -> count); residualBasin is
    // included if any unlabeled spikes were rerouted.
    QMap<int,int> basinCounts;
    for (size_t i = 0; i < rowIdxs.size(); ++i) {
        int lab = res.pointLabels[i];
        if (lab <= 0) {
            lab = residualBasin;
            sawResidual = true;
            ++residualCount;
        }
        rowToBasin.insert(rowIdxs[i], lab);
        basinCounts[lab]++;
    }

    // Per-source spike counts (cid -> count) for the "before" snapshot.
    QMap<int,int> sourceCounts;
    for (int cid : inputs)
        sourceCounts[cid] = static_cast<int>(clusteringData->nbOfSpikes(cid));

    // ── Curation log (before).
    logBefore(CurationLogger::ActionType::WATERSHED, inputs);

    // ── Hand off to the recluster-style integrate pipeline.  This
    // ── dissolves source clusters and emits new ones at IDs strictly
    // ── greater than the previous max — exactly the renumber-after-
    // ── last-cluster behaviour the user expects.
    // Quiesce background view threads before mutating clusteringData:
    // integrateBasinLabeling swaps the row table underneath any reader, and
    // the matrix threads read this layer (unscoped, or via matrixData() in
    // parent view).  Every other membership mutation quiesces first
    // (createNewCluster, groupClusters, the child watershed); this path
    // predated the convention.
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();

    QList<int> newClusterList;
    if (!clusteringData->integrateBasinLabeling(inputs, rowToBasin,
                                                 newClusterList)) {
        // Aborted before any mutation: close the log block with the inputs
        // unchanged and no undo twin, or the open entry would absorb the
        // status flip of the NEXT Ctrl-Z.  The threads are quiesced, so
        // relaunch them, as createNewCluster's empty-selection path does.
        logAfterNotUndoable(inputs);
        if (activeView) activeView->showAllWidgets();
        return 0;
    }
    if (newClusterList.isEmpty()) {
        logAfterNotUndoable(inputs);   // integration yielded nothing
        if (activeView) activeView->showAllWidgets();
        return 0;
    }

    // ── Doc-level undo: same shape as recluster.
    prepareReclusteringUndo(newClusterList, inputs);
    // Same landing as recluster, too: the selection ends on ALL the new parents,
    // applied at the settled point (applyPendingParentSelection, after the deferred
    // realign/renumber, which translates the ids through any renumber).  Until now
    // the palette refresh below selected "what was shown plus the new ones" and
    // the auto-renumber then renamed them under that selection.  The new parents
    // carry new templates, so they are queued for the post-op realign as the
    // recluster's are.
    for (int nf : newClusterList) noteModifiedParent(nf);
    setPendingParentSelection(newClusterList);

    // Hierarchical mode: the watershed relabels every spike of the selected parents
    // into basins found in a 2-D projection, a criterion with no knowledge of the
    // .clc child layer -- and it is multi-source, so one run can scatter the children of
    // several parents across several new ones.  Every child a basin boundary crosses is
    // left straddling, and no new parent gets a covering child.
    //
    // Re-cut HERE, immediately after the parent mutation and before anything is
    // told about it.  Everything below -- addNewClustersToView, newClustersAdded,
    // showAllWidgets, the palette rebuild -- is an observer, and Qt delivers
    // direct connections synchronously, so repairing afterwards means every one of
    // them runs against a layer whose children straddle.  It also means the repair's
    // own childData mutation invalidates the caches those observers just rebuilt,
    // so the refresh is done twice and the first one is wrong.
    // childData-guarded, so flat sessions are untouched.
    if (childData) repairNesting();

    // ── Update colour palette: add new, remove dissolved.  Mirrors
    // ── reclusteringUpdate's main branch.
    KlustersView* mainActiveView = app()->activeView();
    QList<int> clustersToShow;
    {
        const QList<int> currentlyShown = mainActiveView->clusters();
        for (int shownId : currentlyShown)
            if (!inputs.contains(shownId)) clustersToShow.append(shownId);
    }
    QColor color;
    for (int newId : newClusterList) {
        color = clusterHueColor(newId);
        clusterColorList->append(newId, color);
        clustersToShow.append(newId);
    }
    for (int oldId : inputs)
        clusterColorList->remove(oldId);

    // ── View notification.
    for (KlustersView* v : *viewList) {
        const bool isActive = (v == mainActiveView);
        v->addNewClustersToView(inputs, newClusterList, isActive);
        v->updateTraceView(electrodeGroupID, clusterColorList, isActive);
    }
    emit newClustersAdded(inputs);

    if (clusterColorList->isColorChanged())
        clusterColorList->resetAllColorStatus();

    mainActiveView->showAllWidgets();

    refreshActivePalette(clustersToShow);

    // ── Curation-log details ─────────────────────────────────────────────
    // One ACTION_DETAIL record covering: source clusters and their sizes,
    // resolved watershed config (after auto-tune), kernel diagnostics, and
    // per-basin spike counts.  Keys mirror the dipsplit pattern so a
    // downstream reader can treat the WATERSHED records uniformly.
    if (curationLogger && curationLogger->isOpen()) {
        QMap<QString, QVariant> details;
        details.insert(QStringLiteral("algorithm"),
                       QStringLiteral("watershed_2d"));

        // Source side: cluster IDs (in input order) + per-source counts +
        // total spike count fed into the watershed.
        {
            QStringList src;
            for (int cid : inputs) src.append(QString::number(cid));
            details.insert(QStringLiteral("source_clusters"),
                           src.join(QStringLiteral(",")));
            QStringList srcCounts;
            for (int cid : inputs)
                srcCounts.append(QString("%1:%2").arg(cid)
                                 .arg(sourceCounts.value(cid, 0)));
            details.insert(QStringLiteral("source_counts"),
                           srcCounts.join(QStringLiteral(",")));
            details.insert(QStringLiteral("total_input_spikes"),
                           static_cast<qulonglong>(xs.size()));
        }

        // Feature-space the watershed ran in.
        details.insert(QStringLiteral("dim_x"), dimX);
        details.insert(QStringLiteral("dim_y"), dimY);

        // Config: BOTH requested values and resolved (post-auto-tune) values.
        details.insert(QStringLiteral("grid_size"),         c.gridSize);
        details.insert(QStringLiteral("smooth_sigma_req"),  cfg.smoothSigma);
        details.insert(QStringLiteral("smooth_sigma_eff"),  res.effSigma);
        details.insert(QStringLiteral("min_peak_height_req"),
                       cfg.minPeakHeight);
        details.insert(QStringLiteral("min_peak_height_eff"),
                       res.effPeakHeight);
        details.insert(QStringLiteral("min_basin_size_req"),
                       cfg.minBasinSize);
        details.insert(QStringLiteral("min_basin_size_eff"),
                       res.effMinBasinSize);
        details.insert(QStringLiteral("use_local_maxima"),
                       c.useLocalMaxima);

        // Kernel diagnostics.
        details.insert(QStringLiteral("num_peaks"),   res.numPeaks);
        details.insert(QStringLiteral("num_basins"),  res.numBasins);

        // Result side: new cluster IDs and their sizes.  Residual basin
        // (catch-all for spikes that fell outside any peak) is logged
        // separately so downstream tooling can distinguish "watershed
        // basin proper" from "residual leftover".
        {
            QStringList newIds;
            for (int nid : newClusterList) newIds.append(QString::number(nid));
            details.insert(QStringLiteral("new_clusters"),
                           newIds.join(QStringLiteral(",")));

            // Per-basin counts in the order the new IDs were assigned.
            // integrateBasinLabeling sorts new IDs by basin label
            // ascending, so basin 1 → newClusterList[0], basin 2 →
            // newClusterList[1], ..., residualBasin → newClusterList[k].
            QStringList basinPairs;
            const auto basinKeys = basinCounts.keys();   // ascending
            for (int i = 0; i < basinKeys.size() && i < newClusterList.size();
                 ++i) {
                const int basinLabel = basinKeys[i];
                const int newId      = newClusterList[i];
                const int count      = basinCounts.value(basinLabel, 0);
                basinPairs.append(QString("%1:%2").arg(newId).arg(count));
            }
            details.insert(QStringLiteral("new_cluster_counts"),
                           basinPairs.join(QStringLiteral(",")));
        }

        details.insert(QStringLiteral("residual_present"),  sawResidual);
        details.insert(QStringLiteral("residual_count"),    residualCount);

        curationLogger->recordActionDetails(details);
    }

    logPieceShapes(parentData(), newClusterList, QStringLiteral("watershed"), false);
    logAfter(newClusterList);

    return newClusterList.size();
}

// ---------------------------------------------------------------------------
// KlustersDoc::watershedSelectedChildren
//
// The child-layer counterpart of watershedSelectedClusters: split the selected
// children of ONE parent into one new sibling child per density basin.  See the
// header for the layer-naming and same-parent rationale.  The commit shape is
// createNewClusters' child branch, not the parent tail above: the hierarchy
// refresh + parked landing do the palette and view work, and the spikes keep
// their .clu labels, so every basin child lands under the same parent when the
// maps re-derive -- nothing straddles and repairNesting has nothing to do.
// ---------------------------------------------------------------------------
int KlustersDoc::watershedSelectedChildren(const QList<int>& selectedChildren,
                                           const neurosuite::watershed2d::Config& cfg)
{
    if (!childData) return 0;
    KlustersView* activeView = app()->activeView();
    if (!activeView) return 0;

    const int dimX = activeView->abscissaDimension();
    const int dimY = activeView->ordinateDimension();
    QList<int> inputs = selectedChildren;
    if (inputs.isEmpty()) return 0;

    // 0 / 1 are the artifact / noise self children -- never reassigned, exactly
    // as the parent path never reassigns the reserved parents.
    inputs.removeAll(0);
    inputs.removeAll(1);
    if (inputs.isEmpty()) return 0;

    // Same-parent guard (see header).  Guarded here as well as at the preview
    // entry, because the doc cannot assume its caller.
    const int owner = parentOfChild(inputs.first());
    if (owner < 0) return -1;
    for (int a : inputs)
        if (parentOfChild(a) != owner) return -1;

    // ── (x, y) and feature rows from the ATOM layer, named outright.
    std::vector<double> xs;
    std::vector<double> ys;
    std::vector<dataType> rowIdxs;
    {
        size_t totalEst = 0;
        for (int cid : inputs) totalEst += childData->nbOfSpikes(cid);
        xs.reserve(totalEst);
        ys.reserve(totalEst);
        rowIdxs.reserve(totalEst);
    }
    for (int cid : inputs) {
        SortableTable subset;
        if (!childData->spikePositions(cid, subset)) continue;
        const dataType n = subset.nbOfColumns();
        for (dataType i = 1; i <= n; ++i) {
            const dataType row = subset(1, i);
            xs.push_back(static_cast<double>(childData->featureValue(row, dimX)));
            ys.push_back(static_cast<double>(childData->featureValue(row, dimY)));
            rowIdxs.push_back(row);
        }
    }
    if (xs.size() < 50) return 0;     // not enough points to cluster

    // ── Run watershed, with the same auto-tune the parent path uses.
    neurosuite::watershed2d::Config c = cfg;
    if (c.minPeakHeight <= 0)
        c.minPeakHeight = std::max(3, static_cast<int>(xs.size() / 2000));
    if (c.minBasinSize <= 0)
        c.minBasinSize  = std::max(20, static_cast<int>(xs.size() / 500));

    neurosuite::watershed2d::Result res = neurosuite::watershed2d::run(xs, ys, c);
    if (!res.ok || res.numBasins == 0) return 0;
    if (res.numBasins == 1) return 0;             // one basin: nothing to split

    // ── Feature-row -> basin, unlabeled spikes to the residual basin, exactly
    // as the parent path: integrateBasinLabeling's contract is that every
    // source spike carries a basin.
    QHash<dataType, int> rowToBasin;
    rowToBasin.reserve(static_cast<int>(rowIdxs.size()));
    const int residualBasin = res.numBasins + 1;
    for (size_t i = 0; i < rowIdxs.size(); ++i) {
        int lab = res.pointLabels[i];
        if (lab <= 0) lab = residualBasin;
        rowToBasin.insert(rowIdxs[i], lab);
    }

    // Quiesce background view threads before mutating childData: the scoped
    // matrix threads read the child layer, and integrateBasinLabeling swaps the
    // row table underneath any reader (same reason as createNewCluster; the
    // parent watershed above predates the quiesce convention and still runs
    // unquiesced -- observed, not changed here).
    for (KlustersView* view : *viewList)
        view->supersedeAllViewThreads();

    // Atom-layer log entry: snapshots on childData with layer=child, not
    // undo-paired (the child stack is invisible to the logger's status walk).
    logChildBefore(CurationLogger::ActionType::WATERSHED, inputs);
    QList<int> newChildList;
    if (!childData->integrateBasinLabeling(inputs, rowToBasin, newChildList)
            || newChildList.isEmpty()) {
        // Nothing was mutated, but the threads are quiesced: relaunch them,
        // as createNewCluster's empty-selection path does.
        activeView->showAllWidgets();
        logChildAfter(inputs);
        return 0;
    }
    if (curationLogger && curationLogger->isOpen() && logActionOpen)
        curationLogger->recordActionDetails({{ QStringLiteral("n_basins"), res.numBasins },
                                             { QStringLiteral("n_points"), static_cast<int>(xs.size()) },
                                             { QStringLiteral("parent"), owner }});
    logPieceShapes(*childData, newChildList, QStringLiteral("watershed"), true);
    logChildAfter(newChildList);

    // One self-snapshotting childData edit (integrateBasinLabeling calls
    // prepareUndo internally) -> one ChildEdit on the child-undo timeline, so
    // Ctrl+Shift+Z reverts the whole split: the basin children are removed and
    // the source children restored.  All sources dissolve, so they are the
    // deleted set; there is no surviving side to list as modified.
    ChildEdit e; e.added = newChildList; e.deleted = inputs;
    recordChildEdit(e);

    // Child-primary refresh + settled-point landing, mirroring
    // createNewClusters' child branch.
    syncChildColors();
    rebuildHierarchyFromData();
    emit hierarchyChanged();
    for (int c : newChildList) noteModifiedChild(c);      // the new children, for the automatic realign
    setPendingChildSelection(newChildList);
    emit hierarchyChildrenCreated(newChildList);
    modified = true;

    return newChildList.size();
}
